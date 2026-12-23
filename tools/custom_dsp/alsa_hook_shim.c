#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "dsp_internal.h"
#include <stdlib.h>
#include <string.h>

static int resampler_settings;

int dsp_hook_get_resampler_mode(void) {
    return __sync_fetch_and_add(&resampler_settings,0)&0xff;
}

int dsp_hook_get_resampler_phase(void) {
    return __sync_fetch_and_add(&resampler_settings,0)>>8;
}

#if defined(__linux__) || defined(DSP_TEST_BT_HOOK)
#include <pthread.h>

static void reload_resampler(const dsp_config *c) {
    __sync_lock_test_and_set(&resampler_settings,(c->resampler_phase<<8)|c->resampler);
}

static const char *config_path(void) {
    const char *path=getenv("CUSTOM_DSP_CONFIG");
    return path ? path : "/WALKMAN/DSP/custom_dsp.ini";
}
#endif

#ifdef __linux__
#include <dlfcn.h>
#include <errno.h>

static void symbol_fn(void *target, void *lib, const char *name, const char *version) {
    void *p=version ? dlvsym(lib,name,version) : dlsym(lib,name);
    memcpy(target,&p,sizeof(p));
}
#endif

#if defined(__linux__) || defined(DSP_TEST_BT_HOOK)
#ifndef __linux__
#include "tests/mock_bt.h"
#else
#include <stdio.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>
#endif

typedef int (*bt_status_fn)(uint32_t, uint32_t, uint8_t);
typedef int (*bt_send_fn)(uint16_t, uint8_t *);
static pthread_mutex_t bt_resolve_lock=PTHREAD_MUTEX_INITIALIZER;

#ifdef __linux__
typedef void (*bt_notify_fn)(void *, uint32_t, uint32_t, uint32_t, uint8_t);
static pthread_once_t bt_report_once=PTHREAD_ONCE_INIT;
static pthread_mutex_t bt_info_lock=PTHREAD_MUTEX_INITIALIZER;
static bt_notify_fn real_bt_notify;
static uint32_t bt_info_rate, bt_info_channels, bt_info_codec, bt_info_flag;
static uint32_t bt_packets;

#define BT_INFO_PATH "/tmp/v221_bt_info.json"
#define BT_NOTIFY_SYMBOL "_ZN2bt26BtAvSrcComponentIfReceiver17NotifySoundStatusE15btmw_av_codec_tj17btmw_av_channel_tb"

static const char *bt_codec_name(uint32_t codec) {
    switch (codec) {
    case 1: return "SBC";
    case 2: return "AAC";
    case 5: return "LDAC";
    case 6: return "aptX";
    case 7: return "aptX HD";
    default: return "A2DP";
    }
}

static void publish_bt_info(int active, uint32_t rate, uint32_t channels,
                            uint32_t codec, uint32_t flag) {
    char tmp[]=BT_INFO_PATH ".tmp.XXXXXX";
    struct timeval now;
    FILE *file;
    int ok, fd;
    if (gettimeofday(&now,NULL)!=0) return;
    fd=mkstemp(tmp);
    if (fd<0) return;
    file=fdopen(fd,"w");
    if (file) {
        ok=fprintf(file,"{\"active\":%s,\"sample_rate\":%u,\"channels\":%u,"
                        "\"codec\":\"%s\",\"codec_flag\":%u,\"updated_ms\":%lld}\n",
                   active ? "true" : "false",rate,channels,bt_codec_name(codec),flag,
                   (long long)now.tv_sec*1000+now.tv_usec/1000)>0;
        if (ok) ok=fchmod(fd,0644)==0;
        if (fclose(file)!=0) ok=0;
        if (ok && rename(tmp,BT_INFO_PATH)==0) return;
    } else {
        close(fd);
    }
    unlink(tmp);
}

static void *bt_info_loop(void *unused) {
    struct sched_param p={0};
    uint32_t last_packets=0, rate=0, channels=0, codec=0, flag=0;
    int quiet=2, previous=-1, ticks=2;
    (void)unused;
#ifdef SCHED_IDLE
    if (pthread_setschedparam(pthread_self(),SCHED_IDLE,&p)!=0)
#endif
    {
        (void)pthread_setschedparam(pthread_self(),SCHED_OTHER,&p);
#ifdef SYS_gettid
        (void)setpriority(PRIO_PROCESS,(int)syscall(SYS_gettid),15);
#endif
    }
    for (;;) {
        uint32_t packets=__sync_fetch_and_add(&bt_packets,0);
        uint32_t r, c, k, f;
        int active;
        if (packets!=last_packets) quiet=0;
        else if (quiet<2) ++quiet;
        last_packets=packets;
        active=quiet<2;
        pthread_mutex_lock(&bt_info_lock);
        r=bt_info_rate;
        c=bt_info_channels;
        k=bt_info_codec;
        f=bt_info_flag;
        pthread_mutex_unlock(&bt_info_lock);
        if (active!=previous || r!=rate || c!=channels || k!=codec || f!=flag ||
            (active && ticks>=2)) {
            publish_bt_info(active,r,c,k,f);
            previous=active;
            rate=r;
            channels=c;
            codec=k;
            flag=f;
            ticks=0;
        }
        sleep(1);
        if (ticks<2) ++ticks;
    }
    return NULL;
}

static void start_bt_info(void) {
    pthread_t thread;
    if (pthread_create(&thread,NULL,bt_info_loop,NULL)==0)
        (void)pthread_detach(thread);
}

static void resolve_bt_notify(void) {
    static void *lib;
    if (!lib) lib=dlopen("libBtCompIf.so",RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
    if (lib) symbol_fn(&real_bt_notify,lib,BT_NOTIFY_SYMBOL,NULL);
    if (!real_bt_notify) symbol_fn(&real_bt_notify,RTLD_NEXT,BT_NOTIFY_SYMBOL,NULL);
}

/* libBtCompIf's PLT call carries the negotiated codec, unlike SetSoundStatus's SCMS flag. */
void bt_notify_sound_status(void *,uint32_t,uint32_t,uint32_t,uint8_t)
    __asm__(BT_NOTIFY_SYMBOL);
void bt_notify_sound_status(void *receiver,uint32_t codec,uint32_t rate,
                            uint32_t channels,uint8_t scms) {
    bt_notify_fn notify;
    pthread_mutex_lock(&bt_resolve_lock);
    if (!real_bt_notify) resolve_bt_notify();
    notify=real_bt_notify;
    pthread_mutex_unlock(&bt_resolve_lock);
    if (notify) notify(receiver,codec,rate,channels,scms);
    pthread_mutex_lock(&bt_info_lock);
    bt_info_codec=codec;
    pthread_mutex_unlock(&bt_info_lock);
}
#endif

static pthread_once_t a2dp_once=PTHREAD_ONCE_INIT;
static pthread_mutex_t a2dp_lock=PTHREAD_MUTEX_INITIALIZER;
static dsp_engine *a2dp_engine;
static unsigned int a2dp_engine_rate=44100;
static uint32_t a2dp_rate=44100, a2dp_channels=2;
static bt_status_fn real_bt_status;
static bt_send_fn real_bt_send;

static void init_a2dp(void) {
    dsp_config_watcher *watcher;
    dsp_config c;
    a2dp_engine=dsp_create(a2dp_engine_rate);
    if (!a2dp_engine) return;
    dsp_config_init(&c);
    if (dsp_set_config(a2dp_engine,&c)!=DSP_OK) return;
    watcher=dsp_config_watch_hook(config_path(),a2dp_engine,0,reload_resampler);
    /* Load the current settings before the first packet, then watch for updates. */
    (void)dsp_config_poll(watcher);
}

int dsp_a2dp_write(dsp_format pcm_format, unsigned int sample_rate, const void *input, void *output, size_t frames) {
    int result;
    pthread_once(&a2dp_once,init_a2dp);
    if (!a2dp_engine) return DSP_ERROR;
    pthread_mutex_lock(&a2dp_lock);
    if (sample_rate!=a2dp_engine_rate && dsp_set_sample_rate(a2dp_engine,sample_rate)!=DSP_OK) {
        pthread_mutex_unlock(&a2dp_lock);
        return DSP_ERROR;
    }
    a2dp_engine_rate=sample_rate;
    result=dsp_process(a2dp_engine,pcm_format,input,output,frames);
    pthread_mutex_unlock(&a2dp_lock);
    return result;
}

static void resolve_bt(void) {
#ifdef __linux__
    static void *lib;
    if (!lib) lib=dlopen("libBtMw.so",RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
    if (!real_bt_status && lib)
        symbol_fn(&real_bt_status,lib,"BtMwAvSrcRequestSetSoundStatus",NULL);
    if (!real_bt_send && lib)
        symbol_fn(&real_bt_send,lib,"BtMwAvSrcRequestSendData",NULL);
    if (!real_bt_status)
        symbol_fn(&real_bt_status,RTLD_NEXT,"BtMwAvSrcRequestSetSoundStatus",NULL);
    if (!real_bt_send)
        symbol_fn(&real_bt_send,RTLD_NEXT,"BtMwAvSrcRequestSendData",NULL);
#else
    if (mock_bt_loaded()) {
        real_bt_status=mock_bt_status;
        real_bt_send=mock_bt_send;
    }
#endif
}

int BtMwAvSrcRequestSetSoundStatus(uint32_t sample_rate, uint32_t channels, uint8_t codec_flag) {
    bt_status_fn status;
    int result;
    status=real_bt_status;
    if (!status) {
        pthread_mutex_lock(&bt_resolve_lock);
        if (!real_bt_status) resolve_bt();
        status=real_bt_status;
        pthread_mutex_unlock(&bt_resolve_lock);
    }
    __sync_lock_test_and_set(&a2dp_rate,sample_rate);
    __sync_lock_test_and_set(&a2dp_channels,channels);
    result=status ? status(sample_rate,channels,codec_flag) : 1;
#ifdef __linux__
    if (result==0) {
        pthread_mutex_lock(&bt_info_lock);
        bt_info_rate=sample_rate;
        bt_info_channels=channels;
        bt_info_flag=codec_flag;
        pthread_mutex_unlock(&bt_info_lock);
        pthread_once(&bt_report_once,start_bt_info);
    }
#endif
    return result;
}

static int send_bt_packet(bt_send_fn send_fn,uint16_t length,uint8_t *data) {
    int result=send_fn(length,data);
#ifdef __linux__
    /* No clock, filesystem I/O, or telemetry mutex in the packet path. */
    if (result==0 && length && data) __sync_fetch_and_add(&bt_packets,1);
#endif
    return result;
}

int BtMwAvSrcRequestSendData(uint16_t length, uint8_t *data) {
    bt_send_fn send_fn;
    uint32_t rate, channels;
    send_fn=real_bt_send;
    if (!send_fn) {
        pthread_mutex_lock(&bt_resolve_lock);
        if (!real_bt_send) resolve_bt();
        send_fn=real_bt_send;
        pthread_mutex_unlock(&bt_resolve_lock);
    }
    if (!send_fn) return 1;
    rate=__sync_fetch_and_add(&a2dp_rate,0);
    channels=__sync_fetch_and_add(&a2dp_channels,0);
    if (data && channels==2 && length>=4 && (length&3u)==0 &&
        (rate==44100 || rate==48000 || rate==88200 || rate==96000)) {
        pthread_once(&a2dp_once,init_a2dp);
        if (a2dp_engine) {
            uint8_t chunk_buf[8192];
            while (length) {
                uint16_t chunk_len=length>sizeof(chunk_buf) ? sizeof(chunk_buf) : length;
                uint8_t *out_buf=data;
                int result;
                pthread_mutex_lock(&a2dp_lock);
                if (rate!=a2dp_engine_rate && dsp_set_sample_rate(a2dp_engine,rate)==DSP_OK)
                    a2dp_engine_rate=rate;
                if (rate==a2dp_engine_rate &&
                    dsp_process(a2dp_engine,DSP_S16_LE,data,chunk_buf,chunk_len/4)==DSP_OK)
                    out_buf=chunk_buf;
                pthread_mutex_unlock(&a2dp_lock);
                result=send_bt_packet(send_fn,chunk_len,out_buf);
                if (result!=0) return result;
                data+=chunk_len;
                length-=chunk_len;
            }
            return 0;
        }
    }
    return send_bt_packet(send_fn,length,data);
}
#else
int dsp_a2dp_write(dsp_format format, unsigned int rate, const void *input, void *output, size_t frames) { (void)format; (void)rate; (void)input; (void)output; (void)frames; return DSP_ERROR; }
#endif

#ifdef __linux__
typedef long snd_pcm_sframes_t;
typedef unsigned long snd_pcm_uframes_t;
typedef snd_pcm_sframes_t (*write_fn)(void *, const void *, snd_pcm_uframes_t);
typedef int (*hw_fn)(void *, void *);
typedef int (*close_fn)(void *);
typedef int (*hw_get_rate_fn)(const void *, unsigned int *, int *);
typedef int (*hw_get_fn)(const void *, unsigned int *);
typedef int (*hw_format_fn)(const void *, int *);
typedef int (*hw_alloc_fn)(void **);
typedef void (*hw_free_fn)(void *);

static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_mutex_t hook_lock = PTHREAD_MUTEX_INITIALIZER;
static dsp_engine *engine;
static dsp_config_watcher *watcher;
static dsp_hotkey_monitor *hotkey;
static write_fn real_write;
static hw_fn real_hw_params, current;
static close_fn real_close;
static hw_alloc_fn alloc;
static hw_free_fn release;
static hw_get_rate_fn get_rate;
static hw_get_fn get_channels;
static hw_format_fn get_format;
static void *configured_pcm;
static dsp_format format;
static size_t sample_size;
static unsigned char scratch[4096*2*4];

/* The HAL can load ALSA into a local scope that RTLD_NEXT cannot search. */
static void resolve_alsa(void) {
    void *lib;
    if (real_write) return;
    lib=dlopen("libasound.so",RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
    if (!lib) lib=dlopen("libasound.so.2",RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
    if (!lib) return;
    symbol_fn(&real_write,lib,"snd_pcm_writei",NULL);
    if (!real_write) { dlclose(lib); return; }
    /* Keep the handle open while its function pointers are cached. */
    symbol_fn(&real_hw_params,lib,"snd_pcm_hw_params",NULL);
    symbol_fn(&real_close,lib,"snd_pcm_close",NULL);
    symbol_fn(&current,lib,"snd_pcm_hw_params_current",NULL);
    symbol_fn(&alloc,lib,"snd_pcm_hw_params_malloc",NULL);
    symbol_fn(&release,lib,"snd_pcm_hw_params_free",NULL);
    /* The older ALSA_0.9 getters return the value instead of filling an out parameter. */
    symbol_fn(&get_rate,lib,"snd_pcm_hw_params_get_rate","ALSA_0.9.0rc4");
    symbol_fn(&get_channels,lib,"snd_pcm_hw_params_get_channels","ALSA_0.9.0rc4");
    symbol_fn(&get_format,lib,"snd_pcm_hw_params_get_format","ALSA_0.9.0rc4");
}

static void hotkey_toggle(void *context) { (void)context; (void)dsp_alsa_toggle_bypass(); }

static void init(void) {
    const char *enable_hotkey;
    dsp_config c;
    engine=dsp_create(44100);
    if (!engine) return;
    dsp_config_init(&c);
    if (dsp_set_config(engine,&c)!=DSP_OK) return;
    watcher=dsp_config_watch_hook(config_path(),engine,1,reload_resampler);
    if (watcher) (void)dsp_config_poll(watcher);
    enable_hotkey=getenv("CUSTOM_DSP_HOTKEY");
    if (enable_hotkey && strcmp(enable_hotkey,"1")==0)
        hotkey=dsp_hotkey_start(hotkey_toggle,NULL);
}

static void configure(void *pcm) {
    void *params=NULL;
    unsigned int rate, channels;
    int f, valid;
    if (!pcm || configured_pcm==pcm) return;
    configured_pcm=NULL;
    sample_size=0;
    if (!current || !alloc || !release || !get_rate || !get_channels || !get_format ||
        alloc(&params)!=0 || !params) return;
    valid=current(pcm,params)==0 && get_rate(params,&rate,NULL)==0 &&
        get_channels(params,&channels)==0 && get_format(params,&f)==0;
    release(params);
    if (!valid) return;
    if (channels!=2) { configured_pcm=pcm; return; }
    switch (f) {
    case 2: format=DSP_S16_LE; break;
    case 6: format=DSP_S24_LE; break;
    case 32: format=DSP_S24_3LE; break;
    case 10: format=DSP_S32_LE; break;
    case 14: format=DSP_FLOAT_LE; break;
    default: configured_pcm=pcm; return; /* Includes DSD_U32_LE (48). */
    }
    if (dsp_set_sample_rate(engine,rate)!=DSP_OK) return;
    sample_size=format==DSP_S16_LE ? 2 : (format==DSP_S24_3LE ? 3 : 4);
    configured_pcm=pcm;
}

int dsp_alsa_configure(void *pcm, dsp_format pcm_format, unsigned int sample_rate, unsigned int pcm_channels) {
    int result;
    if (!pcm || !pcm_channels || pcm_format<DSP_S16_LE || pcm_format>DSP_S24_LE) return DSP_ERROR;
    pthread_once(&once,init);
    pthread_mutex_lock(&hook_lock);
    result=dsp_set_sample_rate(engine,sample_rate);
    if (result==DSP_OK) {
        format=pcm_format;
        sample_size=pcm_channels!=2 ? 0 : (format==DSP_S16_LE ? 2 : (format==DSP_S24_3LE ? 3 : 4));
        configured_pcm=pcm;
    }
    pthread_mutex_unlock(&hook_lock);
    return result;
}

int dsp_alsa_set_direct_source(int direct) { pthread_once(&once,init); return dsp_set_direct_source(engine,direct); }
int dsp_alsa_set_native_dsd(int native) { pthread_once(&once,init); return dsp_set_native_dsd(engine,native); }
int dsp_alsa_toggle_bypass(void) {
    dsp_config c;
    pthread_once(&once,init);
    if (dsp_get_config(engine,&c)!=DSP_OK) return DSP_ERROR;
    c.bypass=!c.bypass;
    if (dsp_set_config(engine,&c)!=DSP_OK) return DSP_ERROR;
    pthread_once(&a2dp_once,init_a2dp);
    return dsp_set_config(a2dp_engine,&c);
}

int snd_pcm_hw_params(void *pcm, void *params) {
    hw_fn write_params;
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    write_params=real_hw_params;
    if (pcm==configured_pcm) configured_pcm=NULL;
    pthread_mutex_unlock(&hook_lock);
    return write_params ? write_params(pcm,params) : -ENOSYS;
}

int snd_pcm_close(void *pcm) {
    close_fn close_pcm;
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    close_pcm=real_close;
    if (pcm==configured_pcm) configured_pcm=NULL;
    pthread_mutex_unlock(&hook_lock);
    return close_pcm ? close_pcm(pcm) : -ENOSYS;
}

snd_pcm_sframes_t snd_pcm_writei(void *pcm, const void *buffer, snd_pcm_uframes_t frames) {
    snd_pcm_sframes_t total=0;
    size_t offset=0, chunk;
    const unsigned char *input=(const unsigned char *)buffer;
    pthread_once(&once,init);
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    if (!real_write) { pthread_mutex_unlock(&hook_lock); return -ENOSYS; }
    if (!engine || !pcm || !buffer || !frames) {
        pthread_mutex_unlock(&hook_lock);
        return real_write(pcm,buffer,frames);
    }
    configure(pcm);
    if (!sample_size) { pthread_mutex_unlock(&hook_lock); return real_write(pcm,buffer,frames); }
    while (offset<frames) {
        snd_pcm_sframes_t result;
        const unsigned char *part=input+offset*sample_size*2;
        chunk=frames-offset; if (chunk>4096) chunk=4096;
        result=real_write(pcm,dsp_process(engine,format,part,scratch,chunk)==DSP_OK ? scratch : part,chunk);
        if (result<0) { pthread_mutex_unlock(&hook_lock); return total ? total : result; }
        offset+=(size_t)result; total+=result;
        if ((size_t)result<chunk) break;
    }
    pthread_mutex_unlock(&hook_lock);
    return total;
}
#else
int dsp_alsa_configure(void *pcm, dsp_format format, unsigned int rate, unsigned int channels) { (void)pcm; (void)format; (void)rate; (void)channels; return DSP_ERROR; }
int dsp_alsa_set_direct_source(int direct) { (void)direct; return DSP_ERROR; }
int dsp_alsa_set_native_dsd(int native) { (void)native; return DSP_ERROR; }
int dsp_alsa_toggle_bypass(void) { return DSP_ERROR; }
#endif
