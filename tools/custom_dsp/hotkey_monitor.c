#include "dsp_internal.h"
#include <stdlib.h>

int dsp_hold_gesture_update(dsp_hold_gesture *gesture, int value, long long event_ms) {
    if (value != 0 && value != 1) return 0;
    if (gesture->edges && (event_ms < gesture->started_ms ||
                           event_ms - gesture->started_ms > 3000))
        gesture->edges = 0;
    if (value != (gesture->edges % 2 == 0)) return 0;
    if (!gesture->edges) gesture->started_ms = event_ms;
    if (++gesture->edges != 4) return 0;
    gesture->edges = 0;
    return 1;
}

#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

struct dsp_hotkey_monitor {
    dsp_hotkey_callback callback;
    void *context;
    int running;
    pthread_t thread;
};

static void priority(void) {
    struct sched_param p;
    memset(&p,0,sizeof(p));
#ifdef SCHED_IDLE
    if (pthread_setschedparam(pthread_self(),SCHED_IDLE,&p)==0) return;
#endif
#ifdef SYS_gettid
    (void)setpriority(PRIO_PROCESS,(int)syscall(SYS_gettid),10);
#endif
}

static int open_hold_device(void) {
    DIR *d=opendir("/dev/input");
    struct dirent *ent;
    int fd=-1;

    if (!d) return -1;
    while ((ent=readdir(d))!=NULL) {
        char path[280], name[64]={0};
        int clock_id=CLOCK_MONOTONIC;
        int len;
        if (strncmp(ent->d_name,"event",5)) continue;
        len=snprintf(path,sizeof(path),"/dev/input/%s",ent->d_name);
        if (len<0 || (size_t)len>=sizeof(path)) continue;
        fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
        if (fd<0) continue;
        if (ioctl(fd,EVIOCGNAME(sizeof(name)-1),name)>=0 &&
            strcmp(name,"icx_key")==0 && ioctl(fd,EVIOCSCLOCKID,&clock_id)==0)
            break;
        close(fd);
        fd=-1;
    }
    closedir(d);
    return fd;
}

static void *monitor_loop(void *arg) {
    dsp_hotkey_monitor *m=(dsp_hotkey_monitor *)arg;
    struct pollfd input={-1,POLLIN,0};
    dsp_hold_gesture gesture={0,0};
    int dropped=0;

    priority();
    while (__sync_fetch_and_add(&m->running,0)) {
        int ready;
        if (input.fd<0) {
            gesture.edges=0;
            dropped=0;
            input.fd=open_hold_device();
            if (input.fd<0) {
                (void)poll(NULL,0,500);
                continue;
            }
        }
        ready=poll(&input,1,100);
        if (ready<0 && errno==EINTR) continue;
        if (ready<0 || (input.revents&(POLLERR|POLLHUP|POLLNVAL))) {
            close(input.fd);
            input.fd=-1;
            continue;
        }
        if (!(input.revents&POLLIN)) continue;
        while (__sync_fetch_and_add(&m->running,0)) {
            struct input_event ev;
            ssize_t n=read(input.fd,&ev,sizeof(ev));
            if (n<0 && errno==EINTR) continue;
            if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) break;
            if (n!=(ssize_t)sizeof(ev)) {
                close(input.fd);
                input.fd=-1;
                break;
            }
            if (ev.type==EV_SYN && ev.code==SYN_DROPPED) {
                gesture.edges=0;
                dropped=1;
            } else if (dropped) {
                if (ev.type==EV_SYN && ev.code==SYN_REPORT) dropped=0;
            } else if (ev.type==EV_KEY && ev.code==KEY_H) {
                /* NW-A40 wm_key reports HOLD through icx_key as KEY_H, not EV_SW. */
                long long ms=(long long)ev.time.tv_sec*1000+ev.time.tv_usec/1000;
                if (dsp_hold_gesture_update(&gesture,ev.value,ms) && m->callback)
                    m->callback(m->context);
            }
        }
    }
    if (input.fd>=0) close(input.fd);
    return NULL;
}

dsp_hotkey_monitor *dsp_hotkey_start(dsp_hotkey_callback callback, void *context) {
    dsp_hotkey_monitor *m=(dsp_hotkey_monitor *)calloc(1,sizeof(*m));
    if (!m) return NULL;
    m->callback=callback; m->context=context; m->running=1;
    if (pthread_create(&m->thread,NULL,monitor_loop,m)!=0) { free(m); return NULL; }
    return m;
}

void dsp_hotkey_stop(dsp_hotkey_monitor *m) {
    if (!m) return;
    __sync_lock_release(&m->running); pthread_join(m->thread,NULL); free(m);
}
#else
struct dsp_hotkey_monitor { int unused; };
dsp_hotkey_monitor *dsp_hotkey_start(dsp_hotkey_callback callback, void *context) { (void)callback; (void)context; return NULL; }
void dsp_hotkey_stop(dsp_hotkey_monitor *monitor) { (void)monitor; }
#endif
