#include "dsp_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#ifdef __linux__
#include <pthread.h>
#include <unistd.h>
#include <sys/syscall.h>
#endif

struct dsp_config_watcher {
    char *path;
    dsp_engine *engine;
    time_t mtime;
    long nsec;
    long size;
    int initialized, running;
#ifdef __linux__
    pthread_t thread;
    pthread_mutex_t lock;
#endif
};

static int file_stat(const char *path, long *mtime, long *nsec, long *size) {
#if defined(__arm__) && defined(__linux__) && defined(SYS_stat64)
    /* Linux ARM EABI stat64 syscall layout, independent of glibc's time64
       stat/stat64 ABI changes. This is the layout used by Linux 3.10. */
    struct old_stat64 {
        uint64_t dev; unsigned char pad0[4]; uint32_t ino_low;
        uint32_t mode, nlink, uid, gid; uint64_t rdev; unsigned char pad3[4];
        int64_t size; uint32_t blksize; uint64_t blocks;
        uint32_t atime, atime_nsec, mtime, mtime_nsec, ctime, ctime_nsec;
        uint64_t ino;
    } st;
    if (syscall(SYS_stat64,path,&st)!=0) return DSP_ERROR;
    *mtime=(long)st.mtime; *nsec=(long)st.mtime_nsec; *size=(long)st.size;
    return DSP_OK;
#else
    struct stat st;
    if (stat(path,&st)!=0) return DSP_ERROR;
    *mtime=(long)st.st_mtime; *size=(long)st.st_size;
#ifdef __linux__
    *nsec=st.st_mtim.tv_nsec;
#else
    *nsec=0;
#endif
    return DSP_OK;
#endif
}

int dsp_config_poll(dsp_config_watcher *w) {
    long mtime, nsec, size; dsp_config c; int result;
    if (!w) return DSP_ERROR;
#ifdef __linux__
    pthread_mutex_lock(&w->lock);
#endif
    if (file_stat(w->path,&mtime,&nsec,&size)!=DSP_OK) {
#ifdef __linux__
        pthread_mutex_unlock(&w->lock);
#endif
        return DSP_ERROR;
    }
    if (w->initialized && mtime==w->mtime && size==w->size) {
#ifdef __linux__
        if (nsec!=w->nsec) goto changed;
#endif
#ifdef __linux__
        pthread_mutex_unlock(&w->lock);
#endif
        return DSP_NO_CHANGE;
    }
#ifdef __linux__
changed:
#endif
    if (dsp_get_config(w->engine,&c)!=DSP_OK) {
#ifdef __linux__
        pthread_mutex_unlock(&w->lock);
#endif
        return DSP_ERROR;
    }
    if (dsp_parse_config_file(w->path,&c)!=DSP_OK || dsp_set_config(w->engine,&c)!=DSP_OK) {
#ifdef __linux__
        pthread_mutex_unlock(&w->lock);
#endif
        return DSP_ERROR;
    }
    w->mtime=mtime; w->size=size; w->initialized=1;
#ifdef __linux__
    w->nsec=nsec;
    pthread_mutex_unlock(&w->lock);
#endif
    result=DSP_OK; return result;
}

#ifdef __linux__
static void *watch_loop(void *arg) {
    dsp_config_watcher *w=(dsp_config_watcher *)arg;
    while (__sync_fetch_and_add(&w->running,0)) { dsp_config_poll(w); usleep(250000); }
    return NULL;
}
#endif

dsp_config_watcher *dsp_config_watch(const char *path, dsp_engine *engine) {
    dsp_config_watcher *w;
    if (!path || !engine) return NULL;
    w=(dsp_config_watcher *)calloc(1,sizeof(*w)); if (!w) return NULL;
    w->path=(char *)malloc(strlen(path)+1); if (!w->path) { free(w); return NULL; }
    strcpy(w->path,path); w->engine=engine; w->running=1;
#ifdef __linux__
    pthread_mutex_init(&w->lock,NULL);
    if (pthread_create(&w->thread,NULL,watch_loop,w)!=0) { pthread_mutex_destroy(&w->lock); free(w->path); free(w); return NULL; }
#endif
    return w;
}

void dsp_config_watch_destroy(dsp_config_watcher *w) {
    if (!w) return;
#ifdef __linux__
    __sync_lock_release(&w->running);
    pthread_join(w->thread,NULL); pthread_mutex_destroy(&w->lock);
#endif
    free(w->path); free(w);
}
