#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "custom_dsp.h"
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>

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
static dsp_engine *a2dp_engine;
static dsp_config_watcher *watcher;
static dsp_config_watcher *a2dp_watcher;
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
static unsigned int a2dp_rate=44100;
static dsp_format format;
static size_t sample_size;
static unsigned char scratch[4096*2*4];

static void symbol_fn(void *target, void *lib, const char *name, const char *version) {
    void *p=version ? dlvsym(lib,name,version) : dlsym(lib,name);
    memcpy(target,&p,sizeof(p));
}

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
    const char *path, *enable_hotkey;
    dsp_config c;
    engine=dsp_create(44100);
    a2dp_engine=dsp_create(a2dp_rate);
    if (!engine || !a2dp_engine) return;
    dsp_config_init(&c);
    if (dsp_set_config(engine,&c)!=DSP_OK) return;
    if (dsp_set_config(a2dp_engine,&c)!=DSP_OK) return;
    path=getenv("CUSTOM_DSP_CONFIG");
    if (!path) path="/WALKMAN/DSP/custom_dsp.ini";
    watcher=dsp_config_watch_presets(path,engine);
    a2dp_watcher=dsp_config_watch(path,a2dp_engine);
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
    case 32: format=DSP_S24_3LE; break;
    case 10: format=DSP_S32_LE; break;
    case 14: format=DSP_FLOAT_LE; break;
    default: configured_pcm=pcm; return;
    }
    if (dsp_set_sample_rate(engine,rate)!=DSP_OK) return;
    sample_size=format==DSP_S16_LE ? 2 : (format==DSP_S24_3LE ? 3 : 4);
    configured_pcm=pcm;
}

int dsp_alsa_configure(void *pcm, dsp_format pcm_format, unsigned int sample_rate, unsigned int pcm_channels) {
    int result;
    if (!pcm || !pcm_channels || pcm_format<DSP_S16_LE || pcm_format>DSP_FLOAT_LE) return DSP_ERROR;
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
int dsp_a2dp_write(dsp_format format, unsigned int rate, const void *input, void *output, size_t frames) { (void)format; (void)rate; (void)input; (void)output; (void)frames; return DSP_ERROR; }
int a2dp_pcm_write(dsp_format format, unsigned int rate, const void *input, void *output, size_t frames) { return dsp_a2dp_write(format,rate,input,output,frames); }
int dsp_alsa_configure(void *pcm, dsp_format format, unsigned int rate, unsigned int channels) { (void)pcm; (void)format; (void)rate; (void)channels; return DSP_ERROR; }
int dsp_alsa_set_direct_source(int direct) { (void)direct; return DSP_ERROR; }
int dsp_alsa_set_native_dsd(int native) { (void)native; return DSP_ERROR; }
int dsp_alsa_toggle_bypass(void) { return DSP_ERROR; }
#endif
