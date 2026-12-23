#include "dsp_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#ifdef __linux__
#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#include <sys/syscall.h>
#endif

struct dsp_config_watcher {
    char *path;
    const char *last_path;
    dsp_engine *engine;
    void (*on_reload)(const dsp_config *);
    void (*on_tick)(dsp_engine *);
    dsp_config last;
    char last_preset[DSP_PRESET_NAME_MAX+1];
    time_t mtime;
    long nsec;
    long size;
    int initialized, running;
#ifdef __linux__
    pthread_t thread;
    pthread_mutex_t lock;
    int publish_presets, refresh_presets;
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
    if (syscall(SYS_stat64,path,&st)!=0 || !S_ISREG(st.mode)) return DSP_ERROR;
    *mtime=(long)st.mtime; *nsec=(long)st.mtime_nsec; *size=(long)st.size;
    return DSP_OK;
#else
    struct stat st;
    if (stat(path,&st)!=0 || !S_ISREG(st.st_mode)) return DSP_ERROR;
    *mtime=(long)st.st_mtime; *size=(long)st.st_size;
#ifdef __linux__
    *nsec=st.st_mtim.tv_nsec;
#else
    *nsec=0;
#endif
    return DSP_OK;
#endif
}

static int config_poll(dsp_config_watcher *w, int refresh) {
    long mtime, nsec, size; dsp_config c; int result=DSP_ERROR;
    char preset[DSP_PRESET_NAME_MAX+1];
    const char *path;
    if (!w) return DSP_ERROR;
#ifdef __linux__
    pthread_mutex_lock(&w->lock);
#endif
    path=w->path;
#ifdef __linux__
    if (w->refresh_presets) {
        path=DSP_CONTENTS_DIR "/custom_dsp.ini";
        if (access(path,R_OK)!=0 || file_stat(path,&mtime,&nsec,&size)!=DSP_OK || size==0)
            path=DSP_DATA_DIR "/custom_dsp.ini";
    }
#endif
    if (file_stat(path,&mtime,&nsec,&size)!=DSP_OK) goto done;
    if (!refresh && w->initialized && strcmp(path,w->last_path)==0 &&
        mtime==w->mtime && size==w->size && nsec==w->nsec) {
        result=DSP_NO_CHANGE;
        goto done;
    }
    /* A reload starts with inline/default settings, not the previous preset. */
    dsp_config_init(&c);
    if (dsp_parse_config_with_preset(path,&c,preset)!=DSP_OK) goto done;
    if (refresh && w->initialized && strcmp(path,w->last_path)==0 && mtime==w->mtime && size==w->size &&
        nsec==w->nsec && dsp_config_equal(&w->last,&c) && strcmp(w->last_preset,preset)==0) {
        result=DSP_NO_CHANGE;
        goto done;
    }
    if (dsp_config_write_preset(w->engine,&c,preset)!=DSP_OK) goto done;
    if (w->on_reload) w->on_reload(&c);
    w->last=c;
    strcpy(w->last_preset,preset);
    w->last_path=path;
    w->mtime=mtime; w->size=size; w->nsec=nsec; w->initialized=1;
    result=DSP_OK;
done:
#ifdef __linux__
    pthread_mutex_unlock(&w->lock);
#endif
    return result;
}

int dsp_config_poll(dsp_config_watcher *w) { return config_poll(w,0); }

#ifdef __linux__
#define PRESET_COUNT 64
#define PRESET_LIST "/tmp/custom_dsp_presets.txt"
typedef char preset_names[PRESET_COUNT][DSP_PRESET_NAME_MAX+1];

static void collect_presets(const char *directory, preset_names names, size_t *count) {
    DIR *dir=opendir(directory);
    struct dirent *entry;
    if (!dir) return;
    while ((entry=readdir(dir))!=NULL) {
        size_t i;
        char path[sizeof(DSP_CONTENTS_DIR)+DSP_PRESET_NAME_MAX+2];
        long sec, ns, size;
        if (!dsp_preset_name_valid(entry->d_name) ||
            (entry->d_type!=DT_REG && entry->d_type!=DT_UNKNOWN)) continue;
        snprintf(path,sizeof(path),"%s/%s",directory,entry->d_name);
        if (file_stat(path,&sec,&ns,&size)!=DSP_OK) continue;
        for (i=0;i<*count && strcmp(names[i],entry->d_name)<0;++i) {}
        if (i==PRESET_COUNT || (i<*count && strcmp(names[i],entry->d_name)==0)) continue;
        if (*count<PRESET_COUNT) ++*count;
        if (i+1<*count) memmove(names[i+1],names[i],(*count-i-1)*sizeof(names[0]));
        strcpy(names[i],entry->d_name);
    }
    closedir(dir);
}

static void publish_presets(void) {
    preset_names names;
    size_t i, count=0;
    char tmp[]=PRESET_LIST ".XXXXXX";
    FILE *f;
    int fd, ok=1;
    collect_presets(DSP_CONTENTS_DIR,names,&count);
    collect_presets(DSP_DATA_DIR,names,&count);
    fd=mkstemp(tmp);
    if (fd<0) return;
    f=fdopen(fd,"w");
    if (f) {
        for (i=0;i<count && ok;++i) ok=fprintf(f,"%s\n",names[i])>=0;
        if (fchmod(fd,0644)!=0) ok=0;
        if (fclose(f)!=0) ok=0;
        if (ok && rename(tmp,PRESET_LIST)==0) return;
    } else close(fd);
    unlink(tmp);
}

static void watcher_priority(void) {
    struct sched_param p;
    memset(&p,0,sizeof(p));
#ifdef SCHED_IDLE
    if (pthread_setschedparam(pthread_self(),SCHED_IDLE,&p)==0) return;
#endif
    (void)pthread_setschedparam(pthread_self(),SCHED_OTHER,&p);
#ifdef SYS_gettid
    (void)setpriority(PRIO_PROCESS,(int)syscall(SYS_gettid),15);
#endif
}

static void *watch_loop(void *arg) {
    dsp_config_watcher *w=(dsp_config_watcher *)arg;
    unsigned tick=0;
    watcher_priority();
    while (__sync_fetch_and_add(&w->running,0)) {
        int refresh=w->refresh_presets && tick==0;
        if (refresh && w->publish_presets) publish_presets();
        config_poll(w,refresh);
        if (w->on_tick) w->on_tick(w->engine);
        tick=(tick+1)%6;
        usleep(500000);
    }
    return NULL;
}
#endif

dsp_config_watcher *dsp_config_watch_hook(const char *path, dsp_engine *engine, int presets,
                                         void (*on_reload)(const dsp_config *),
                                         void (*on_tick)(dsp_engine *)) {
    dsp_config_watcher *w;
    if (!path || !engine) return NULL;
    w=(dsp_config_watcher *)calloc(1,sizeof(*w)); if (!w) return NULL;
    w->path=(char *)malloc(strlen(path)+1); if (!w->path) { free(w); return NULL; }
    strcpy(w->path,path); w->engine=engine; w->running=1; w->on_reload=on_reload;
    w->on_tick=on_tick;
#ifdef __linux__
    w->refresh_presets=strcmp(path,DSP_CONTENTS_DIR "/custom_dsp.ini")==0 ||
        strcmp(path,DSP_DATA_DIR "/custom_dsp.ini")==0;
    w->publish_presets=presets;
    pthread_mutex_init(&w->lock,NULL);
    if (pthread_create(&w->thread,NULL,watch_loop,w)!=0) { pthread_mutex_destroy(&w->lock); free(w->path); free(w); return NULL; }
#else
    (void)presets;
#endif
    return w;
}

dsp_config_watcher *dsp_config_watch(const char *path, dsp_engine *engine) { return dsp_config_watch_hook(path,engine,0,NULL,NULL); }
dsp_config_watcher *dsp_config_watch_presets(const char *path, dsp_engine *engine) { return dsp_config_watch_hook(path,engine,1,NULL,NULL); }

void dsp_config_watch_destroy(dsp_config_watcher *w) {
    if (!w) return;
#ifdef __linux__
    __sync_lock_release(&w->running);
    pthread_join(w->thread,NULL); pthread_mutex_destroy(&w->lock);
#endif
    free(w->path); free(w);
}
