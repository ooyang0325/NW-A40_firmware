#include "custom_dsp.h"
#include <stdlib.h>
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
#include "dsp_compat.h"

#define DSP_DEVICES 32
struct dsp_hotkey_monitor {
    dsp_hotkey_callback callback;
    void *context;
    int running;
    pthread_t thread;
};

static long long now_ms(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)!=0) return 0;
    return (long long)t.tv_sec*1000+t.tv_nsec/1000000;
}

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

static void open_devices(struct pollfd *fds) {
    DIR *d=opendir("/dev/input"); struct dirent *ent; int i;
    if (!d) return;
    while ((ent=readdir(d))!=NULL) {
        if (strncmp(ent->d_name,"event",5)) continue;
        for (i=0;i<DSP_DEVICES;++i) if (fds[i].fd<0) {
            char path[280];
            if (snprintf(path,sizeof(path),"/dev/input/%s",ent->d_name)>0) fds[i].fd=open(path,O_RDONLY|O_NONBLOCK);
            break;
        }
    }
    closedir(d);
}

static int switch_on(int fd) {
    unsigned char state[16]={0};
    if (ioctl(fd,EVIOCGSW(sizeof(state)),state)<0) return -1;
    return (state[SW_LID/8]&(1u<<(SW_LID%8))) || (state[SW_KEYPAD_SLIDE/8]&(1u<<(SW_KEYPAD_SLIDE%8))) || (state[SW_TABLET_MODE/8]&(1u<<(SW_TABLET_MODE%8)));
}

static void *monitor_loop(void *arg) {
    dsp_hotkey_monitor *m=(dsp_hotkey_monitor *)arg;
    struct pollfd fds[DSP_DEVICES];
    int up=0, down=0, hold=0, fired=0, i, held[DSP_DEVICES]={0};
    long long start=0, last=0;
    for (i=0;i<DSP_DEVICES;++i) { fds[i].fd=-1; fds[i].events=POLLIN; }
    priority();
    while (__sync_fetch_and_add(&m->running,0)) {
        int ready;
        if (now_ms()-last>5000) {
            open_devices(fds); last=now_ms();
            for (i=0;i<DSP_DEVICES;++i) if (fds[i].fd>=0) { int h=switch_on(fds[i].fd); if (h>=0) held[i]=h; }
            hold=0; for (i=0;i<DSP_DEVICES;++i) if (held[i]) hold=1;
        }
        ready=poll(fds,DSP_DEVICES,100);
        if (ready<0 && errno==EINTR) continue;
        for (i=0;i<DSP_DEVICES;++i) {
            if (fds[i].fd<0 || !(fds[i].revents&(POLLIN|POLLERR|POLLHUP))) continue;
            if (fds[i].revents&(POLLERR|POLLHUP)) { close(fds[i].fd); fds[i].fd=-1; held[i]=0; continue; }
            while (1) {
                struct input_event ev;
                ssize_t n=read(fds[i].fd,&ev,sizeof(ev));
                if (n!=(ssize_t)sizeof(ev)) break;
                if (ev.type==EV_SW && (ev.code==SW_LID || ev.code==SW_KEYPAD_SLIDE || ev.code==SW_TABLET_MODE)) {
                    held[i]=ev.value!=0; hold=0;
                    { int j; for (j=0;j<DSP_DEVICES;++j) if (held[j]) hold=1; }
                    if (hold) { start=0; fired=0; up=down=0; }
                }
                if (hold || ev.type!=EV_KEY || ev.value==2) continue;
                if (ev.code==KEY_VOLUMEUP) up=ev.value!=0;
                if (ev.code==KEY_VOLUMEDOWN) down=ev.value!=0;
                if (up && down) { if (!start) start=now_ms(); }
                else { start=0; fired=0; }
            }
        }
        if (!hold && up && down && start && !fired && now_ms()-start>=1500) {
            fired=1; if (m->callback) m->callback(m->context);
        }
    }
    for (i=0;i<DSP_DEVICES;++i) if (fds[i].fd>=0) close(fds[i].fd);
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
