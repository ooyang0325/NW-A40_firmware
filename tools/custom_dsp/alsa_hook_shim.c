#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "custom_dsp.h"
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#include <dlfcn.h>
#include <pthread.h>

typedef long snd_pcm_sframes_t;
typedef unsigned long snd_pcm_uframes_t;
typedef snd_pcm_sframes_t (*write_fn)(void *, const void *, snd_pcm_uframes_t);
typedef int (*hw_fn)(void *, void *);
typedef int (*hw_get_rate_fn)(const void *, unsigned int *, int *);
typedef int (*hw_get_fn)(const void *, unsigned int *);
typedef int (*hw_format_fn)(const void *, int *);
typedef int (*hw_alloc_fn)(void **);
typedef void (*hw_free_fn)(void *);

static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_mutex_t hook_lock = PTHREAD_MUTEX_INITIALIZER;
static dsp_engine *engine;
static dsp_engine *a2dp_engine;
static dsp_config_watcher *watcher;
static dsp_config_watcher *a2dp_watcher;
static dsp_hotkey_monitor *hotkey;
static write_fn next_write;
static void *configured_pcm;
static unsigned int rate=44100, channels=2;
static unsigned int a2dp_rate=44100;
static dsp_format format=DSP_S16_LE;
static int known_format=1;
static unsigned char scratch[4096*2*4];

static void symbol_fn(void *target, const char *name) { void *p=dlsym(RTLD_NEXT,name); memcpy(target,&p,sizeof(p)); }

static void hotkey_toggle(void *context) { (void)context; (void)dsp_alsa_toggle_bypass(); }

static void init(void) {
    const char *path;
    dsp_config c;
    symbol_fn(&next_write,"snd_pcm_writei");
    engine=dsp_create(rate);
    a2dp_engine=dsp_create(rate);
    if (!engine || !a2dp_engine) return;
    dsp_config_init(&c);
    if (dsp_set_config(engine,&c)!=DSP_OK) return;
    if (dsp_set_config(a2dp_engine,&c)!=DSP_OK) return;
    path=getenv("CUSTOM_DSP_CONFIG");
    if (!path) path="/WALKMAN/DSP/custom_dsp.ini";
    watcher=dsp_config_watch(path,engine);
    a2dp_watcher=dsp_config_watch(path,a2dp_engine);
    hotkey=dsp_hotkey_start(hotkey_toggle,NULL);
}

static void configure(void *pcm) {
    hw_fn current; hw_alloc_fn alloc; hw_free_fn release;
    hw_get_rate_fn get_rate; hw_get_fn get_channels; hw_format_fn get_format;
    void *params=NULL;
    unsigned int r=rate, ch=channels;
    int f=2, dir=0;
    if (!pcm || configured_pcm==pcm) return;
    symbol_fn(&current,"snd_pcm_hw_params_current"); symbol_fn(&alloc,"snd_pcm_hw_params_malloc");
    symbol_fn(&release,"snd_pcm_hw_params_free"); symbol_fn(&get_rate,"snd_pcm_hw_params_get_rate");
    symbol_fn(&get_channels,"snd_pcm_hw_params_get_channels"); symbol_fn(&get_format,"snd_pcm_hw_params_get_format");
    if (current && alloc && release) {
        if (alloc(&params)==0 && params) {
            if (current(pcm,params)==0) {
                if (get_rate && get_rate(params,&r,&dir)==0 && r>=8000 && r<=384000) rate=r;
                if (get_channels && get_channels(params,&ch)==0 && ch>=1 && ch<=8) channels=ch;
                if (get_format) (void)get_format(params,&f);
            }
            release(params);
        }
    }
    switch (f) {
    case 2: format=DSP_S16_LE; known_format=1; break;
    case 32: format=DSP_S24_3LE; known_format=1; break;
    case 10: format=DSP_S32_LE; known_format=1; break;
    case 14: format=DSP_FLOAT_LE; known_format=1; break;
    default: known_format=0; break;
    }
    if (engine) dsp_set_sample_rate(engine,rate);
    configured_pcm=pcm;
}

int dsp_alsa_configure(void *pcm, dsp_format pcm_format, unsigned int sample_rate, unsigned int pcm_channels) {
    if (!sample_rate || !pcm_channels) return DSP_ERROR;
    pthread_once(&once,init);
    pthread_mutex_lock(&hook_lock);
    format=pcm_format; rate=sample_rate; channels=pcm_channels; known_format=1; configured_pcm=pcm;
    if (engine) dsp_set_sample_rate(engine,rate);
    pthread_mutex_unlock(&hook_lock);
    return engine ? DSP_OK : DSP_ERROR;
}

int dsp_a2dp_write(dsp_format pcm_format, unsigned int sample_rate, const void *input, void *output, size_t frames) {
    int r;
    pthread_once(&once,init);
    if (!a2dp_engine) return DSP_ERROR;
    pthread_mutex_lock(&hook_lock);
    if (sample_rate!=a2dp_rate && dsp_set_sample_rate(a2dp_engine,sample_rate)!=DSP_OK) { pthread_mutex_unlock(&hook_lock); return DSP_ERROR; }
    a2dp_rate=sample_rate;
    r=dsp_process(a2dp_engine,pcm_format,input,output,frames);
    pthread_mutex_unlock(&hook_lock); return r;
}

int dsp_alsa_set_direct_source(int direct) { pthread_once(&once,init); return dsp_set_direct_source(engine,direct); }
int dsp_alsa_set_native_dsd(int native) { pthread_once(&once,init); return dsp_set_native_dsd(engine,native); }
int dsp_alsa_toggle_bypass(void) {
    dsp_config c;
    pthread_once(&once,init);
    if (dsp_get_config(engine,&c)!=DSP_OK) return DSP_ERROR;
    c.bypass=!c.bypass;
    if (dsp_set_config(engine,&c)!=DSP_OK) return DSP_ERROR;
    return dsp_set_config(a2dp_engine,&c);
}

int a2dp_pcm_write(dsp_format pcm_format, unsigned int sample_rate, const void *input, void *output, size_t frames) {
    return dsp_a2dp_write(pcm_format,sample_rate,input,output,frames);
}

snd_pcm_sframes_t snd_pcm_writei(void *pcm, const void *buffer, snd_pcm_uframes_t frames) {
    snd_pcm_sframes_t total=0;
    size_t size, offset=0, chunk;
    const unsigned char *input=(const unsigned char *)buffer;
    pthread_once(&once,init);
    if (!next_write) return -1;
    if (!engine) return next_write(pcm,buffer,frames);
    pthread_mutex_lock(&hook_lock);
    configure(pcm);
    if (channels!=2 || !known_format) { pthread_mutex_unlock(&hook_lock); return next_write(pcm,buffer,frames); }
    size=format==DSP_S16_LE ? 2 : (format==DSP_S24_3LE ? 3 : 4);
    while (offset<frames) {
        snd_pcm_sframes_t result;
        chunk=frames-offset; if (chunk>4096) chunk=4096;
        if (dsp_process(engine,format,input+offset*size*2,scratch,chunk)!=DSP_OK) { pthread_mutex_unlock(&hook_lock); return total ? total : -1; }
        result=next_write(pcm,scratch,chunk);
        if (result<0) { pthread_mutex_unlock(&hook_lock); return total ? total : result; }
        offset+=(size_t)result; total+=result;
        if ((size_t)result<chunk) break;
    }
    pthread_mutex_unlock(&hook_lock);
    return total;
}
#else
int dsp_a2dp_write(dsp_format format, unsigned int rate, const void *input, void *output, size_t frames) { (void)format; (void)rate; (void)input; (void)output; (void)frames; return DSP_ERROR; }
int a2dp_pcm_write(dsp_format format, unsigned int rate, const void *input, void *output, size_t frames) { return dsp_a2dp_write(format,rate,input,output,frames); }
int dsp_alsa_configure(void *pcm, dsp_format format, unsigned int rate, unsigned int channels) { (void)pcm; (void)format; (void)rate; (void)channels; return DSP_ERROR; }
int dsp_alsa_set_direct_source(int direct) { (void)direct; return DSP_ERROR; }
int dsp_alsa_set_native_dsd(int native) { (void)native; return DSP_ERROR; }
int dsp_alsa_toggle_bypass(void) { return DSP_ERROR; }
#endif
