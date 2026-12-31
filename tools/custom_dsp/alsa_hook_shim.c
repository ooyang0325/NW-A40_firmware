#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "dsp_internal.h"
#include "chain_telemetry.h"
#include "srconv_neon.h"
#include <stdlib.h>
#include <string.h>

static int resampler_settings;
#if defined(__linux__) || defined(DSP_TEST_BT_HOOK)
static int resampler_watched;
#endif

#ifdef __linux__
static void poll_resampler_standalone(void);
#endif

int dsp_hook_get_resampler_mode(void) {
#ifdef __linux__
    if (!__atomic_load_n(&resampler_watched,__ATOMIC_ACQUIRE)) poll_resampler_standalone();
#endif
    return __sync_fetch_and_add(&resampler_settings,0)&0xff;
}

int dsp_hook_get_resampler_phase(void) {
#ifdef __linux__
    if (!__atomic_load_n(&resampler_watched,__ATOMIC_ACQUIRE)) poll_resampler_standalone();
#endif
    return __sync_fetch_and_add(&resampler_settings,0)>>8;
}

#if defined(__linux__) || defined(DSP_TEST_BT_HOOK)
#include <pthread.h>

static void reload_resampler(const dsp_config *c) {
    __sync_lock_test_and_set(&resampler_settings,(c->resampler_phase<<8)|c->resampler);
    __atomic_store_n(&resampler_watched,1,__ATOMIC_RELEASE);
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
#include <fcntl.h>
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
typedef struct {
    unsigned int rate, channels;
    int format;
    dsp_chain_route route;
    dsp_chain_path path;
    long long last_ms;
} chain_pcm;

#define CHAIN_WIRED_FILE "/tmp/custom_dsp_chain.json"
#define CHAIN_BT_FILE "/tmp/custom_dsp_chain_bt.json"
#define BT_BITS_FILE "/tmp/custom_dsp_bt_bits"
#define SONY_EQ10_FILE "/tmp/custom_dsp_sony_eq10.state"
#define SRC_STATE_FILE "/tmp/custom_dsp_src.state"
#define USB_CAPTURE_STATUS "/proc/asound/card4/pcm0c/sub0/status"
#define CHAIN_MAX_JSON (1152+6*DSP_PRESET_NAME_MAX+2*DSP_SYS_PARAM_MAX)
#define SYS_SET_PARAMS "_ZN3pst8services5sound16SoundServiceImpl9SetParamsERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE"
#define SYS_SET_PARAMS_FILTER "_ZN3pst8services5sound16SoundServiceImpl15SetParamsFilterERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE"
#define SYS_DMP_SET_PARAMS "_ZN3pst8services5sound7profile21SoundServiceParamsDmp9SetParamsERKNSt3__112basic_stringIcNS4_11char_traitsIcEENS4_9allocatorIcEEEE"
#define SYS_FILTER_MGR_SET_PARAMS "_ZN3pst8services5sound17FilterChainMgrDmp9SetParamsERKNSt3__112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE"
#define SYS_FILTER_CHAIN_SET_PARAM "_ZN3pst8services5sound6mobile11FilterChain8SetParamERKNSt3__112basic_stringIcNS4_11char_traitsIcEENS4_9allocatorIcEEEE"
#define DMP_CONFIG_GET "_ZN3pst9dmpconfig9DmpConfig3GetERKNS0_3KeyERi"
#define DMP_CONFIG_SET "_ZN3pst9dmpconfig9DmpConfig3SetERKNS0_3KeyERKib"
#define SYS_STRING_C_STR "_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE5c_strEv"
#define SONY_LOAD_GAIN "_ZN3pst8services5sound6mobile8Eq10band14LoadGainConfigERKNSt3__15arrayINS_9dmpconfig3KeyELj10EEERNS5_IiLj10EEE"
#define SONY_SET_EQ10 "_ZN3pst8services5sound6mobile8Eq10band14SetEffectParamERKNSt3__15arrayIiLj10EEEjRKNS2_16Eq10bandVolTableERKNS1_10TrackParamEP22HQEQ_10bandEQ_Config_tj"
#define SONY_UPDATE_EQ10 "_ZN3pst8services5sound6mobile8Eq10band14UpdateProcCondEbb"
#define SONY_DSD_RESOLVE_PROC_COND "_ZN3pst8services5sound6mobile15dsdprocessrules15ResolveProcCondERKNS3_6ConfigERNS3_8ProcCondE"
#define CONNMGR_SET_RULES "_ZN3pst8services8funcarch7connmgr14ConnMgrService20SetDeviceHandleRulesERNS1_17DeviceHandleRulesE"
#define A2DP_COLLECT_CAP "_ZN3pst8audiohal18AudioHalOutA2dpSnk23CollectOutputCapabilityEv"
#define ADD_INT_BUFFER_CAP "_ZN3pst8audiohal16OutputCapability29AddBytesOfIntBufferCapabilityENS_8services5sound16BytesOfIntBufferE"
#define A2DP_SET_PARAM "_ZN3pst8audiohal18AudioHalOutA2dpSnk14SetOutputParamERKNS0_13AudioHalParamE"

typedef const char *(*sys_c_str_fn)(const void *);
typedef int (*sys_set_params_fn)(void *,const void *);
typedef int (*dmp_config_get_fn)(void *,const int *,int *);
typedef int (*dmp_config_set_fn)(void *,const int *,const int *,int);
typedef int (*sony_load_gain_fn)(void *,const void *,int *);
typedef int (*sony_set_eq10_fn)(void *,const int *,uint32_t,const void *,const void *,void *,uint32_t);
typedef int (*sony_update_eq10_fn)(void *,int,int);
typedef int (*sony_dsd_resolve_fn)(const void *,void *);
typedef short (*sony_hqeq_fn)(int,uint32_t *,uint32_t,uint32_t);
typedef void (*connmgr_set_rules_fn)(void *,uint32_t *);
enum { CONNMGR_RULE_COUNT=12, CONNMGR_A2DP_SINK=5, CONNMGR_UAC_HOST=7 };
static pthread_once_t once=PTHREAD_ONCE_INIT;
static pthread_once_t sys_string_once=PTHREAD_ONCE_INIT;
static pthread_mutex_t sys_lock=PTHREAD_MUTEX_INITIALIZER;
static dsp_sys_state g_sys_state;
static sys_c_str_fn sys_c_str;
static dsp_engine *wired_report_engine;
static void init(void);
static void report_wired(dsp_engine *wired_engine, int usb_in);
static int write_atomic(const char *file, const char *tmp, const char *text, size_t len);

typedef struct {
    int enabled, direct, steps[DSP_SONY_EQ10_BANDS];
} sony_eq10_state;

static void apply_sony_eq10(dsp_engine *e, const sony_eq10_state *state) {
    double gains[DSP_SONY_EQ10_BANDS];
    int i;
    if (!e) return;
    for (i=0;i<DSP_SONY_EQ10_BANDS;++i) gains[i]=state->steps[i]*0.5;
    (void)dsp_set_sony_eq10(e,state->enabled && !state->direct,gains);
}

/* Called with sys_lock, so older callbacks cannot publish over newer state. */
static void update_sony_eq10(dsp_engine *e) {
    static char previous[96];
    char text[sizeof(previous)];
    sony_eq10_state state;
    size_t len;
    int i, n;
    if (!g_sys_state.seen) return;
    state.enabled=dsp_sys_eq10_enabled(&g_sys_state);
    state.direct=g_sys_state.direct_source;
    memcpy(state.steps,g_sys_state.eq10_steps,sizeof(state.steps));
    apply_sony_eq10(e,&state);
    n=snprintf(text,sizeof(text),"enabled=%d direct=%d steps=",state.enabled,state.direct);
    if (n<0 || (size_t)n>=sizeof(text)) return;
    len=(size_t)n;
    for (i=0;i<DSP_SONY_EQ10_BANDS;++i) {
        size_t rem=sizeof(text)-len;
        n=snprintf(text+len,rem,"%d%c",state.steps[i],
                   i+1==DSP_SONY_EQ10_BANDS ? '\n' : ',');
        if (n<0 || (size_t)n>=rem) return;
        len+=(size_t)n;
    }
    if (strcmp(text,previous)!=0 && write_atomic(SONY_EQ10_FILE,SONY_EQ10_FILE ".tmp",text,len))
        memcpy(previous,text,len+1);
}

static void capture_sony_eq10_state(int has_enabled, int enabled, const int *gains) {
    int i;
    pthread_mutex_lock(&sys_lock);
    g_sys_state.seen=1;
    if (has_enabled) {
        g_sys_state.eq.enabled=enabled ? 1 : -1;
        if (enabled) g_sys_state.eq.selected=1;
    }
    if (gains) {
        for (i=0;i<DSP_SONY_EQ10_BANDS;++i) {
            int step=gains[i];
            if (step>DSP_SONY_EQ10_MAX_STEP) step=DSP_SONY_EQ10_MAX_STEP;
            if (step< -DSP_SONY_EQ10_MAX_STEP) step=-DSP_SONY_EQ10_MAX_STEP;
            g_sys_state.eq10_steps[i]=step;
        }
    }
    update_sony_eq10(__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE));
    pthread_mutex_unlock(&sys_lock);
}

static void capture_sony_eq10(const int *gains) {
    if (gains) capture_sony_eq10_state(0,0,gains);
}
static void resolve_sys_string(void) {
    symbol_fn(&sys_c_str,RTLD_DEFAULT,SYS_STRING_C_STR,NULL);
}

static const char *sys_param_string(const void *string) {
    if (!string) return NULL;
    pthread_once(&sys_string_once,resolve_sys_string);
    if (sys_c_str) return sys_c_str(string);
#if UINTPTR_MAX == UINT32_MAX
    {
        const unsigned char *bytes=string;
        const char *data;
        if (!(bytes[0]&1)) return (const char *)bytes+1;
        memcpy(&data,bytes+8,sizeof(data));
        return data;
    }
#else
    return NULL;
#endif
}

static void read_sys_state(dsp_sys_state *state) {
    pthread_mutex_lock(&sys_lock);
    *state=g_sys_state;
    pthread_mutex_unlock(&sys_lock);
}

static void resolve_sound_service_sym(void *target, const char *symbol) {
    static void *lib;
    static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
    void *handle;
    void *fn=NULL;
    pthread_mutex_lock(&lock);
    if (!lib) lib=dlopen("libSoundServiceFw.so",RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
    if (!lib) lib=dlopen("/system/vendor/sony/lib/libSoundServiceFw.so",RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
    handle=lib;
    pthread_mutex_unlock(&lock);
    if (handle) symbol_fn(&fn,handle,symbol,NULL);
    if (!fn) symbol_fn(&fn,RTLD_NEXT,symbol,NULL);
    memcpy(target,&fn,sizeof(fn));
}

static connmgr_set_rules_fn resolve_connmgr_sym(void **handle) {
    static const char *const paths[]={
        "libConnMgrService.so",
        "/system/vendor/sony/lib/libConnMgrService.so"
    };
    connmgr_set_rules_fn real=NULL;
    size_t i;
    for (i=0;i<sizeof(paths)/sizeof(*paths);++i) {
        *handle=dlopen(paths[i],RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
        if (!*handle) continue;
        symbol_fn(&real,*handle,CONNMGR_SET_RULES,NULL);
        if (real) return real;
        dlclose(*handle);
        *handle=NULL;
    }
    symbol_fn(&real,RTLD_NEXT,CONNMGR_SET_RULES,NULL);
    return real;
}

static int read_feature_switch(int (*read_switch)(const char *,int *)) {
    const char *path=getenv("CUSTOM_DSP_CONFIG");
    int enabled=1;
    /* Prefer the live /contents INI whenever mounted (matches dsp_config_watch & DspConfig.qml),
       since early-boot CUSTOM_DSP_CONFIG may have fallen back to /data before /contents mounted. */
    if (read_switch(DSP_CONTENTS_DIR "/custom_dsp.ini",&enabled)==DSP_OK)
        return enabled;
    if (path && *path && read_switch(path,&enabled)==DSP_OK)
        return enabled;
    (void)read_switch(DSP_DATA_DIR "/custom_dsp.ini",&enabled);
    return enabled;
}

static int usb_to_bt_enabled(void) {
    return read_feature_switch(dsp_read_usb_to_bt);
}

static int read_ldac_24bit_enabled(void) {
    return read_feature_switch(dsp_read_ldac_24bit);
}

static void *resolve_local_hook(void *target, const char *name, const char *path, const char *symbol) {
    const char *const candidates[]={name,path};
    int saved_errno=errno;
    void *handle=NULL, *real=NULL;
    size_t i;
    for (i=0;i<sizeof(candidates)/sizeof(*candidates);++i) {
        handle=dlopen(candidates[i],RTLD_LAZY|RTLD_NOLOAD|RTLD_LOCAL);
        if (!handle) continue;
        real=dlsym(handle,symbol);
        if (real) break;
        dlclose(handle);
        handle=NULL;
    }
    if (!real) real=dlsym(RTLD_NEXT,symbol);
    memcpy(target,&real,sizeof(real));
    errno=saved_errno;
    return handle;
}

static void close_local_hook(void *handle) {
    int saved_errno=errno;
    if (handle) dlclose(handle);
    errno=saved_errno;
}

static void *resolve_a2dp_hal(void *target, const char *symbol) {
    return resolve_local_hook(target,"libaudiohal-a2dpsnksingletrack.so",
                              "/system/vendor/sony/lib/libaudiohal-a2dpsnksingletrack.so",symbol);
}

static __thread int in_a2dp_collect_cap;

int a2dp_collect_cap(void *) __asm__(A2DP_COLLECT_CAP);
int a2dp_collect_cap(void *self) {
    int (*real)(void *);
    int saved_errno=errno, previous, result;
    void *handle=resolve_a2dp_hal(&real,A2DP_COLLECT_CAP);
    previous=in_a2dp_collect_cap;
    in_a2dp_collect_cap=1;
    errno=saved_errno;
    result=real ? real(self) : -1;
    saved_errno=errno;
    in_a2dp_collect_cap=previous;
    errno=saved_errno;
    close_local_hook(handle);
    return result;
}

int add_int_buffer_cap(void *,int) __asm__(ADD_INT_BUFFER_CAP);
int add_int_buffer_cap(void *cap,int bytes) {
    int (*real)(void *,int);
    int saved_errno=errno, result;
    void *handle=resolve_a2dp_hal(&real,ADD_INT_BUFFER_CAP);
    if (in_a2dp_collect_cap && bytes==2 && read_ldac_24bit_enabled()) bytes=4;
    errno=saved_errno;
    result=real ? real(cap,bytes) : -1;
    close_local_hook(handle);
    return result;
}

int a2dp_set_output_param(void *,const void *) __asm__(A2DP_SET_PARAM);
int a2dp_set_output_param(void *self,const void *param) {
    static pthread_mutex_t bits_lock=PTHREAD_MUTEX_INITIALIZER;
    int (*real)(void *,const void *);
    void *handle=resolve_a2dp_hal(&real,A2DP_SET_PARAM);
    int result=real ? real(self,param) : -1, saved_errno=errno;
    if (result==0 && param) {
        uint32_t bps;
        memcpy(&bps,(const unsigned char *)param+0x10,sizeof(bps));
        if (bps==4 || bps==2) {
            pthread_mutex_lock(&bits_lock);
            (void)write_atomic(BT_BITS_FILE,BT_BITS_FILE ".tmp",bps==4 ? "32\n" : "16\n",3);
            pthread_mutex_unlock(&bits_lock);
        }
    }
    errno=saved_errno;
    close_local_hook(handle);
    return result;
}

void sony_set_device_handle_rules(void *,uint32_t *) __asm__(CONNMGR_SET_RULES);
void sony_set_device_handle_rules(void *self,uint32_t *rules) {
    int saved_errno=errno;
    void *handle;
    connmgr_set_rules_fn real=resolve_connmgr_sym(&handle);
    uint32_t patched[CONNMGR_RULE_COUNT];
    if (real && rules && rules[CONNMGR_UAC_HOST]==1 && rules[CONNMGR_A2DP_SINK]==0 &&
        usb_to_bt_enabled()) {
        memcpy(patched,rules,sizeof(patched));
        patched[CONNMGR_A2DP_SINK]=1;
        rules=patched;
    }
    errno=saved_errno;
    if (real) real(self,rules);
    if (handle) {
        saved_errno=errno;
        dlclose(handle);
        errno=saved_errno;
    }
}

static int observe_set_params(void *self, const void *string, const char *symbol) {
    sys_set_params_fn real;
    int saved_errno=errno, result;
    const char *param=sys_param_string(string);
    pthread_mutex_lock(&sys_lock);
    dsp_sys_parse_param(&g_sys_state,param);
    update_sony_eq10(__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE));
    pthread_mutex_unlock(&sys_lock);
    resolve_sound_service_sym(&real,symbol);
    errno=saved_errno;
    result=real ? real(self,string) : 0;
    saved_errno=errno;
    {
        dsp_engine *wired=__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE);
        if (wired) report_wired(wired,-1);
    }
    errno=saved_errno;
    return result;
}

int sony_set_params(void *,const void *) __asm__(SYS_SET_PARAMS);
int sony_set_params(void *self,const void *string) {
    return observe_set_params(self,string,SYS_SET_PARAMS);
}

int sony_dmp_set_params(void *,const void *) __asm__(SYS_DMP_SET_PARAMS);
int sony_dmp_set_params(void *self,const void *string) {
    return observe_set_params(self,string,SYS_DMP_SET_PARAMS);
}

int sony_set_params_filter(void *,const void *) __asm__(SYS_SET_PARAMS_FILTER);
int sony_set_params_filter(void *self,const void *string) {
    return observe_set_params(self,string,SYS_SET_PARAMS_FILTER);
}

int sony_filter_mgr_set_params(void *,const void *) __asm__(SYS_FILTER_MGR_SET_PARAMS);
int sony_filter_mgr_set_params(void *self,const void *string) {
    return observe_set_params(self,string,SYS_FILTER_MGR_SET_PARAMS);
}

int sony_filter_chain_set_param(void *,const void *) __asm__(SYS_FILTER_CHAIN_SET_PARAM);
int sony_filter_chain_set_param(void *self,const void *string) {
    return observe_set_params(self,string,SYS_FILTER_CHAIN_SET_PARAM);
}

static void observe_dmpconfig_value(int key, int value) {
    dsp_sys_state before;
    int updated;
    pthread_mutex_lock(&sys_lock);
    memcpy(&before,&g_sys_state,sizeof(before));
    /* Services re-read settings often; only a real change is worth a report. */
    updated=dsp_sys_observe_dmpconfig(&g_sys_state,key,value) &&
        memcmp(&before,&g_sys_state,sizeof(before))!=0;
    if (updated) update_sony_eq10(__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE));
    pthread_mutex_unlock(&sys_lock);
    if (updated) {
        dsp_engine *wired=__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE);
        if (wired) report_wired(wired,-1);
    }
}

int sony_dmpconfig_get(void *,const int *,int *) __asm__(DMP_CONFIG_GET);
int sony_dmpconfig_get(void *self,const int *key,int *value) {
    dmp_config_get_fn real;
    void *handle=resolve_local_hook(&real,"libDmpConfig.so",
                                    "/system/vendor/sony/lib/libDmpConfig.so",DMP_CONFIG_GET);
    int saved_errno=errno, result;
    errno=saved_errno;
    result=real ? real(self,key,value) : -ENOSYS;
    saved_errno=errno;
    if (result==0 && key && value) observe_dmpconfig_value(*key,*value);
    errno=saved_errno;
    close_local_hook(handle);
    return result;
}

int sony_dmpconfig_set(void *,const int *,const int *,int) __asm__(DMP_CONFIG_SET);
int sony_dmpconfig_set(void *self,const int *key,const int *value,int flush) {
    dmp_config_set_fn real;
    void *handle=resolve_local_hook(&real,"libDmpConfig.so",
                                    "/system/vendor/sony/lib/libDmpConfig.so",DMP_CONFIG_SET);
    int saved_errno=errno, result;
    errno=saved_errno;
    result=real ? real(self,key,value,flush) : -ENOSYS;
    saved_errno=errno;
    if (result==0 && key && value) observe_dmpconfig_value(*key,*value);
    errno=saved_errno;
    close_local_hook(handle);
    return result;
}

int sony_eq10_load_gain(void *,const void *,int *) __asm__(SONY_LOAD_GAIN);
int sony_eq10_load_gain(void *self,const void *keys,int *gains) {
    sony_load_gain_fn real;
    int saved_errno=errno, result;
    resolve_sound_service_sym(&real,SONY_LOAD_GAIN);
    errno=saved_errno;
    result=real ? real(self,keys,gains) : -ENOSYS;
    saved_errno=errno;
    if (result==0) capture_sony_eq10(gains);
    errno=saved_errno;
    return result;
}

int sony_eq10_set_effect(void *,const int *,uint32_t,const void *,const void *,void *,uint32_t)
    __asm__(SONY_SET_EQ10);
int sony_eq10_set_effect(void *self,const int *gains,uint32_t step,const void *table,
                         const void *track,void *cfg,uint32_t size) {
    sony_set_eq10_fn real;
    int saved_errno=errno;
    if (self) capture_sony_eq10_state(1,((const unsigned char *)self)[0x129]!=0,gains);
    else capture_sony_eq10(gains);
    resolve_sound_service_sym(&real,SONY_SET_EQ10);
    errno=saved_errno;
    return real ? real(self,gains,step,table,track,cfg,size) : -ENOSYS;
}

int sony_dsd_resolve_proc_cond(const void *,void *) __asm__(SONY_DSD_RESOLVE_PROC_COND);
int sony_dsd_resolve_proc_cond(const void *config,void *proc_cond) {
    sony_dsd_resolve_fn real;
    int saved_errno=errno, result;
    resolve_sound_service_sym(&real,SONY_DSD_RESOLVE_PROC_COND);
    errno=saved_errno;
    result=real ? real(config,proc_cond) : -ENOSYS;
    /* NW-A40 CXD3778GF I2S PCM is silent at 352.8/384 kHz; cap DSD->PCM at 176.4/192 kHz. */
    if (result==0 && proc_cond && ((const unsigned char *)proc_cond)[0]) {
        uint32_t rate=0;
        memcpy(&rate,(const unsigned char *)proc_cond+4,sizeof(rate));
        if (rate==352800u || rate==384000u) {
            rate>>=1;
            memcpy((unsigned char *)proc_cond+4,&rate,sizeof(rate));
        }
    }
    return result;
}

int sony_eq10_update_proc_cond(void *,int,int) __asm__(SONY_UPDATE_EQ10);
int sony_eq10_update_proc_cond(void *self,int a,int b) {
    sony_update_eq10_fn real;
    int saved_errno=errno, result;
    resolve_sound_service_sym(&real,SONY_UPDATE_EQ10);
    errno=saved_errno;
    result=real ? real(self,a,b) : 0;
    saved_errno=errno;
    if (self) {
        const unsigned char *obj=(const unsigned char *)self;
        int gains[DSP_SONY_EQ10_BANDS];
        memcpy(gains,obj+0x158,sizeof(gains));
        capture_sony_eq10_state(1,obj[0x129]!=0,gains);
        report_wired(__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE),-1);
    }
    errno=saved_errno;
    return result;
}

short EffectSetParamHQEQ_10bandEQ(int handle,uint32_t *cfg,uint32_t size,uint32_t mode) {
    uint32_t local[0x6c/sizeof(uint32_t)], *copy=local;
    sony_hqeq_fn real;
    int saved_errno=errno;
    short result;
    resolve_sound_service_sym(&real,"EffectSetParamHQEQ_10bandEQ");
    if (!real) { errno=saved_errno; return -ENOSYS; }
    if (cfg && size>=sizeof(local)) {
        pthread_once(&once,init);
        if (dsp_pcm_is_active(__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE))) {
            if (size>sizeof(local)) copy=malloc(size);
            if (copy) {
                memcpy(copy,cfg,size);
                memset(copy+0xd,0,DSP_SONY_EQ10_BANDS*sizeof(*copy));
                errno=saved_errno;
                result=real(handle,copy,size,mode);
                saved_errno=errno;
                if (copy!=local) free(copy);
                errno=saved_errno;
                return result;
            }
        }
    }
    errno=saved_errno;
    return real(handle,cfg,size,mode);
}

typedef struct {
    char json[CHAIN_MAX_JSON];
    long long published_ms;
} chain_report;

static void record_pcm(chain_pcm *p, unsigned int rate, unsigned int channels, int format,
                       dsp_chain_route route, dsp_chain_path path) {
    __atomic_store_n(&p->rate,rate,__ATOMIC_RELAXED);
    __atomic_store_n(&p->channels,channels,__ATOMIC_RELAXED);
    __atomic_store_n(&p->format,format,__ATOMIC_RELAXED);
    __atomic_store_n(&p->route,route,__ATOMIC_RELAXED);
    __atomic_store_n(&p->path,path,__ATOMIC_RELAXED);
    __atomic_store_n(&p->last_ms,dsp_chain_now_ms(),__ATOMIC_RELEASE);
}

static void read_pcm(const chain_pcm *p, dsp_chain_signal *s) {
    s->last_audio_ms=__atomic_load_n(&p->last_ms,__ATOMIC_ACQUIRE);
    s->sample_rate=__atomic_load_n(&p->rate,__ATOMIC_RELAXED);
    s->channels=__atomic_load_n(&p->channels,__ATOMIC_RELAXED);
    s->format=__atomic_load_n(&p->format,__ATOMIC_RELAXED);
    s->route=__atomic_load_n(&p->route,__ATOMIC_RELAXED);
    s->path=__atomic_load_n(&p->path,__ATOMIC_RELAXED);
}

static int write_atomic(const char *file, const char *tmp, const char *text, size_t len) {
    int fd, ok;
    size_t written=0;
    (void)unlink(tmp);
    fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL,0644);
    if (fd<0) return 0;
    while (written<len) {
        ssize_t n=write(fd,text+written,len-written);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) break;
        written+=(size_t)n;
    }
    ok=written==len && fchmod(fd,0644)==0;
    if (close(fd)!=0) ok=0;
    if (ok && rename(tmp,file)==0) return 1;
    unlink(tmp);
    return 0;
}

static void write_chain(const char *file, const char *tmp, const char *json, int len,
                        long long now, chain_report *previous) {
    if (len<0 || strcmp(previous->json,json)==0) return;
    /* Refresh the audio timestamp at most once a second unless other fields change. */
    if (now-previous->published_ms<1000 && previous->json[0] &&
        strncmp(previous->json,json,sizeof("{\"active\":"))==0 &&
        strcmp(strstr(previous->json,",\"route\":"),strstr(json,",\"route\":"))==0) return;
    if (write_atomic(file,tmp,json,(size_t)len)) {
        memcpy(previous->json,json,(size_t)len+1);
        previous->published_ms=now;
    }
}

static int read_snapshot(const char *path, char *out, size_t capacity) {
    size_t used=0;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if (fd<0) return 0;
    while (used<capacity) {
        ssize_t n=read(fd,out+used,capacity-used);
        if (n<0 && errno==EINTR) continue;
        if (n<0) { used=0; break; }
        if (!n) break;
        used+=(size_t)n;
    }
    close(fd);
    if (used==capacity || !used || memchr(out,0,used)) return 0;
    out[used]=0;
    return 1;
}

static int usb_capture_running(void) {
    char status[512];
    return read_snapshot(USB_CAPTURE_STATUS,status,sizeof(status)) && strstr(status,"RUNNING")!=NULL;
}

static int copy_wired_sys_report(char *json, int len, size_t capacity) {
    char wired[CHAIN_MAX_JSON];
    const char *tail;
    char *dest;
    size_t prefix, suffix;
    if (!read_snapshot(CHAIN_WIRED_FILE,wired,sizeof(wired))) return len;
    tail=dsp_sys_observed_json_tail(wired);
    dest=strstr(json,",\"sys_seen\":false");
    if (!tail || !dest) return len;
    prefix=(size_t)(dest-json);
    suffix=strlen(tail);
    if (prefix+suffix>=capacity) return len;
    memcpy(dest,tail,suffix+1);
    return (int)(prefix+suffix);
}

static void publish_chain(const char *file, const char *tmp, dsp_engine *engine,
                          const dsp_chain_signal *signal, chain_report *previous) {
    char json[CHAIN_MAX_JSON];
    long long now=dsp_chain_now_ms();
    int len=dsp_format_chain_json(json,sizeof(json),engine,signal,now);
    if (len>=0 && signal->route==DSP_CHAIN_BT && !signal->sys.seen)
        len=copy_wired_sys_report(json,len,sizeof(json));
    write_chain(file,tmp,json,len,now,previous);
}

static int read_sony_eq10(sony_eq10_state *state, const char *text) {
    int i;
    if (strncmp(text,"enabled=",8)!=0 || (text[8]!='0' && text[8]!='1') ||
        strncmp(text+9," direct=",8)!=0 || (text[17]!='0' && text[17]!='1') ||
        strncmp(text+18," steps=",7)!=0) return 0;
    state->enabled=text[8]=='1';
    state->direct=text[17]=='1';
    text+=25;
    for (i=0;i<DSP_SONY_EQ10_BANDS;++i) {
        int step, negative=*text=='-';
        if (negative) ++text;
        if (*text<'0' || *text>'9') return 0;
        step=*text++-'0';
        if (*text>='0' && *text<='9') step=10*step+(*text++-'0');
        if (step>DSP_SONY_EQ10_MAX_STEP ||
            *text++!=(i+1==DSP_SONY_EQ10_BANDS ? '\n' : ',')) return 0;
        state->steps[i]=negative ? -step : step;
    }
    return *text==0;
}

typedef void (*bt_notify_fn)(void *, uint32_t, uint32_t, uint32_t, uint8_t);
static pthread_once_t bt_report_once=PTHREAD_ONCE_INIT;
static pthread_mutex_t bt_info_lock=PTHREAD_MUTEX_INITIALIZER;
static bt_notify_fn real_bt_notify;
static uint32_t bt_info_rate, bt_info_channels, bt_info_codec, bt_info_flag;
static uint32_t bt_info_codec_atomic;
static int bt_input_bits=16, bt_ldac_encoder_s32=0;
static uint32_t bt_packets;
static chain_pcm bt_pcm={.format=DSP_CHAIN_UNKNOWN,.route=DSP_CHAIN_BT};
static dsp_engine *bt_report_engine;

#define BT_INFO_PATH "/tmp/v221_bt_info.json"
#define BT_NOTIFY_SYMBOL "_ZN2bt26BtAvSrcComponentIfReceiver17NotifySoundStatusE15btmw_av_codec_tj17btmw_av_channel_tb"

static int read_bt_input_bits(void) {
    char text[4];
    if (!read_snapshot(BT_BITS_FILE,text,sizeof(text))) return 0;
    if (strcmp(text,"32\n")==0) return 32;
    return strcmp(text,"16\n")==0 ? 16 : 0;
}

static void update_bt_input_bits(void) {
    __atomic_store_n(&bt_input_bits,read_bt_input_bits()==32 ? 32 : 16,__ATOMIC_RELEASE);
}

static void *resolve_blueangel(void *target, const char *symbol) {
    return resolve_local_hook(target,"libbluetooth.blueangel.so",
                              "/system/lib/libbluetooth.blueangel.so",symbol);
}

static uint32_t ldac_encoder_wlength(uint32_t wlength) {
    int enabled=read_ldac_24bit_enabled();
    int bits=read_bt_input_bits();
    /* Explicitly force 2 (S16_LE) when disabled because libbluetooth.blueangel.so
       retains 4 in global_ldac_wlength after any prior 24-bit LDAC session. */
    uint32_t chosen=(enabled && bits!=16) ? 4u : 2u;
    (void)wlength;
    __atomic_store_n(&bt_ldac_encoder_s32,chosen==4u,__ATOMIC_RELEASE);
    __atomic_store_n(&bt_input_bits,bits==32 ? 32 : 16,__ATOMIC_RELEASE);
    return chosen;
}

int btmtk_a2dp_stream_data_ldac_encoder_init(uint32_t a1,uint32_t a2,uint32_t a3,
                                            uint32_t a4,uint32_t a5,uint32_t wlength,
                                            uint32_t mtu,uint32_t a8) {
    int (*real)(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t);
    int saved_errno=errno, result;
    void *handle=resolve_blueangel(&real,"btmtk_a2dp_stream_data_ldac_encoder_init");
    wlength=ldac_encoder_wlength(wlength);
    errno=saved_errno;
    result=real ? real(a1,a2,a3,a4,a5,wlength,mtu,a8) : -1;
    close_local_hook(handle);
    return result;
}

void btmtk_a2dp_ldac_set_ldac_wlength(uint8_t wlength) {
    void (*real)(uint8_t);
    int saved_errno=errno;
    void *handle=resolve_blueangel(&real,"btmtk_a2dp_ldac_set_ldac_wlength");
    wlength=(uint8_t)ldac_encoder_wlength(wlength);
    errno=saved_errno;
    if (real) real(wlength);
    close_local_hook(handle);
}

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
    static chain_report previous_chain;
    char eq10_text[96];
    sony_eq10_state eq10={0};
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
        dsp_chain_signal signal={0};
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
        read_pcm(&bt_pcm,&signal);
        read_sys_state(&signal.sys);
        if (!signal.sys.seen)
            memcpy(signal.sys.eq10_steps,eq10.steps,sizeof(eq10.steps));
        signal.bt_codec=k;
        signal.usb_in=usb_capture_running();
        publish_chain(CHAIN_BT_FILE,CHAIN_BT_FILE ".tmp",
                      __atomic_load_n(&bt_report_engine,__ATOMIC_ACQUIRE),&signal,&previous_chain);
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
        for (int i=0;i<4;++i) {
            sony_eq10_state next={0};
            update_bt_input_bits();
            if (!read_snapshot(SONY_EQ10_FILE,eq10_text,sizeof(eq10_text)) || !read_sony_eq10(&next,eq10_text))
                memset(&next,0,sizeof(next));
            if (next.enabled!=eq10.enabled || next.direct!=eq10.direct ||
                memcmp(next.steps,eq10.steps,sizeof(next.steps))!=0) {
                eq10=next;
                apply_sony_eq10(__atomic_load_n(&bt_report_engine,__ATOMIC_ACQUIRE),&eq10);
            }
            usleep(250000);
        }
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
    pthread_mutex_lock(&bt_info_lock);
    bt_info_codec=codec;
    __atomic_store_n(&bt_info_codec_atomic,codec,__ATOMIC_RELAXED);
    pthread_mutex_unlock(&bt_info_lock);
    if (notify) notify(receiver,codec,rate,channels,scms);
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
    watcher=dsp_config_watch_hook(config_path(),a2dp_engine,0,reload_resampler,NULL);
    /* Load the current settings before the first packet, then watch for updates. */
    (void)dsp_config_poll(watcher);
#ifdef __linux__
    __atomic_store_n(&bt_report_engine,a2dp_engine,__ATOMIC_RELEASE);
    pthread_once(&bt_report_once,start_bt_info);
#endif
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
#ifdef __linux__
    if (status) {
        int saved_errno=errno;
        update_bt_input_bits();
        errno=saved_errno;
    }
#endif
    result=status ? status(sample_rate,channels,codec_flag) : 1;
#ifdef __linux__
    if (result==0) {
        pthread_once(&a2dp_once,init_a2dp);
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

#ifdef __linux__
static void downconvert_bt_pcm(uint8_t *pcm, size_t samples) {
    size_t i;
    for (i=0;i<samples;++i) {
        const uint8_t *sample=pcm+4*i;
        uint32_t bits=(uint32_t)sample[0]|((uint32_t)sample[1]<<8)|
                      ((uint32_t)sample[2]<<16)|((uint32_t)sample[3]<<24);
        /* Bias into the unsigned range to round without overflow or signed shifts. */
        uint32_t biased=bits^UINT32_C(0x80000000);
        int32_t rounded=(int32_t)(biased>>16)-32768+(int32_t)((biased>>15)&1u);
        if (rounded>32767) rounded=32767;
        pcm[2*i]=(uint8_t)rounded;
        pcm[2*i+1]=(uint8_t)((uint16_t)rounded>>8);
    }
}

static int send_bt_s32(bt_send_fn send_fn,uint16_t length,uint8_t *data,uint32_t rate,int ldac) {
    uint8_t pcm[8192];
    int first=1;
    while (length) {
        uint16_t chunk=length>sizeof(pcm) ? sizeof(pcm) : length;
        dsp_chain_path path=DSP_CHAIN_DOUBLE;
        int result=dsp_a2dp_write(DSP_S32_LE,rate,data,pcm,chunk/8u);
        if (result!=DSP_OK) {
            memcpy(pcm,data,chunk);
            path=DSP_CHAIN_PERFECT;
        }
        if (!ldac) downconvert_bt_pcm(pcm,chunk/4u);
        result=send_bt_packet(send_fn,ldac ? chunk : (uint16_t)(chunk/2u),pcm);
        if (result!=0) return result;
        if (first) record_pcm(&bt_pcm,rate,2,ldac ? DSP_S32_LE : DSP_S16_LE,DSP_CHAIN_BT,path);
        first=0;
        data+=chunk;
        length-=chunk;
    }
    return 0;
}
#endif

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
#ifdef __linux__
    {
        int input_bits=__atomic_load_n(&bt_input_bits,__ATOMIC_ACQUIRE);
        uint32_t codec=__atomic_load_n(&bt_info_codec_atomic,__ATOMIC_RELAXED);
        if (input_bits==32 && data && channels==2 && length>=8 && (length&7u)==0)
            return send_bt_s32(send_fn,length,data,rate,
                              codec==5 && __atomic_load_n(&bt_ldac_encoder_s32,__ATOMIC_ACQUIRE));
    }
#endif
    if (data && channels==2 && length>=4 && (length&3u)==0 &&
        (rate==44100 || rate==48000 || rate==88200 || rate==96000)) {
        pthread_once(&a2dp_once,init_a2dp);
        if (a2dp_engine) {
            uint8_t chunk_buf[8192];
#ifdef __linux__
            const uint8_t *first=data;
#endif
            while (length) {
                uint16_t chunk_len=length>sizeof(chunk_buf) ? sizeof(chunk_buf) : length;
                uint8_t *out_buf=data;
                dsp_chain_path path=DSP_CHAIN_PERFECT;
                int result;
                pthread_mutex_lock(&a2dp_lock);
                if (rate!=a2dp_engine_rate && dsp_set_sample_rate(a2dp_engine,rate)==DSP_OK)
                    a2dp_engine_rate=rate;
                if (rate==a2dp_engine_rate &&
                    dsp_process_with_path(a2dp_engine,DSP_S16_LE,data,chunk_buf,chunk_len/4,&path)==DSP_OK)
                    out_buf=chunk_buf;
                pthread_mutex_unlock(&a2dp_lock);
                result=send_bt_packet(send_fn,chunk_len,out_buf);
                if (result!=0) return result;
#ifdef __linux__
                if (data==first) record_pcm(&bt_pcm,rate,channels,DSP_S16_LE,DSP_CHAIN_BT,path);
#endif
                data+=chunk_len;
                length-=chunk_len;
            }
            return 0;
        }
    }
    {
        int result=send_bt_packet(send_fn,length,data);
#ifdef __linux__
        if (result==0 && data && channels && length/2u>=channels)
            record_pcm(&bt_pcm,rate,channels,DSP_S16_LE,DSP_CHAIN_BT,DSP_CHAIN_PERFECT);
#endif
        return result;
    }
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
typedef int (*hw_set_time_fn)(void *, void *, unsigned int *, int *);
typedef int (*hw_get_frames_fn)(const void *, snd_pcm_uframes_t *, int *);
typedef int (*hw_get_buf_frames_fn)(const void *, snd_pcm_uframes_t *);
typedef int (*sw_set_frames_fn)(void *, void *, snd_pcm_uframes_t);
typedef int (*pcm_stream_fn)(void *);
typedef int (*hw_alloc_fn)(void **);
typedef void (*hw_free_fn)(void *);
typedef const char *(*pcm_name_fn)(void *);
typedef const char *(*pcm_format_name_fn)(int);

enum {
    LOW_LATENCY_PLAYBACK_BUF_US = 32000u,
    LOW_LATENCY_PLAYBACK_PER_US = 8000u,
    /* MT8590 hw:0,4 (Direct Source PCM) fails with -EIO at 8 ms periods (384 frames @ 48 kHz). */
    LOW_LATENCY_DIRECT_BUF_US = 64000u,
    LOW_LATENCY_DIRECT_PER_US = 16000u,
    LOW_LATENCY_CAPTURE_PER_US = 4000u,
    LOW_LATENCY_CAPTURE_PCM_MAX_US = 20000u
};

static pthread_mutex_t hook_lock = PTHREAD_MUTEX_INITIALIZER;
static dsp_engine *engine;
static dsp_config_watcher *watcher;
static dsp_hotkey_monitor *hotkey;
static write_fn real_write;
static hw_fn real_hw_params, current;
static close_fn real_close;
static hw_alloc_fn alloc;
static hw_free_fn release;
static pcm_name_fn pcm_name;
static pcm_format_name_fn pcm_format_name;
static pcm_stream_fn pcm_stream;
static hw_get_rate_fn get_rate;
static hw_get_fn get_channels;
static hw_format_fn get_format;
static hw_set_time_fn real_set_buffer_time_near, real_set_period_time_near;
static hw_get_frames_fn get_period_size;
static hw_get_buf_frames_fn get_buffer_size;
static sw_set_frames_fn real_sw_set_start_threshold;
static void *configured_pcm;
static void *latency_pcm;
static snd_pcm_uframes_t latency_period, latency_buffer;
static dsp_format format;
static unsigned int wired_rate, wired_channels;
static int wired_format=DSP_CHAIN_UNKNOWN;
static dsp_chain_route wired_route=DSP_CHAIN_WIRED;
static chain_pcm wired_pcm={.format=DSP_CHAIN_UNKNOWN};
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
    symbol_fn(&pcm_name,lib,"snd_pcm_name",NULL);
    symbol_fn(&pcm_format_name,lib,"snd_pcm_format_name",NULL);
    symbol_fn(&pcm_stream,lib,"snd_pcm_stream",NULL);
    /* The older ALSA_0.9 getters/setters use a different ABI than ALSA_0.9.0rc4. */
    symbol_fn(&get_rate,lib,"snd_pcm_hw_params_get_rate","ALSA_0.9.0rc4");
    symbol_fn(&get_channels,lib,"snd_pcm_hw_params_get_channels","ALSA_0.9.0rc4");
    symbol_fn(&get_format,lib,"snd_pcm_hw_params_get_format","ALSA_0.9.0rc4");
    symbol_fn(&real_set_buffer_time_near,lib,"snd_pcm_hw_params_set_buffer_time_near","ALSA_0.9.0rc4");
    symbol_fn(&real_set_period_time_near,lib,"snd_pcm_hw_params_set_period_time_near","ALSA_0.9.0rc4");
    symbol_fn(&get_period_size,lib,"snd_pcm_hw_params_get_period_size","ALSA_0.9.0rc4");
    symbol_fn(&get_buffer_size,lib,"snd_pcm_hw_params_get_buffer_size","ALSA_0.9.0rc4");
    symbol_fn(&real_sw_set_start_threshold,lib,"snd_pcm_sw_params_set_start_threshold",NULL);
}

static void hotkey_toggle(void *context) { (void)context; (void)dsp_alsa_toggle_bypass(); }

static void poll_resampler_standalone(void) {
    static int poll_busy;
    static long long last_poll_ms;
    long long now=dsp_chain_now_ms();
    const char *env_path;
    const char *paths[3];
    dsp_config c;
    int i, saved_errno=errno;
    if (now-__atomic_load_n(&last_poll_ms,__ATOMIC_RELAXED)<500 &&
        __atomic_load_n(&last_poll_ms,__ATOMIC_RELAXED)>0) return;
    if (!__sync_bool_compare_and_swap(&poll_busy,0,1)) return;
    if (now-last_poll_ms>=500 || last_poll_ms==0) {
        __atomic_store_n(&last_poll_ms,now,__ATOMIC_RELAXED);
        env_path=getenv("CUSTOM_DSP_CONFIG");
        paths[0]=DSP_CONTENTS_DIR "/custom_dsp.ini";
        paths[1]=(env_path && *env_path) ? env_path : NULL;
        paths[2]=DSP_DATA_DIR "/custom_dsp.ini";
        for (i=0;i<3;++i) {
            if (!paths[i]) continue;
            /* The parser only overrides keys that are present in the file. */
            dsp_config_init(&c);
            if (dsp_parse_ini_file(paths[i],&c)==DSP_OK) {
                __sync_lock_test_and_set(&resampler_settings,(c.resampler_phase<<8)|c.resampler);
                break;
            }
        }
    }
    __sync_lock_release(&poll_busy);
    errno=saved_errno;
}

void dsp_hook_publish_src(int in_rate, int out_rate, int settings, long long now_ms) {
    static int src_pub_busy;
    static long long last_pub_ms;
    static int last_in, last_out, last_set;
    char text[64];
    int len, saved_errno;
    /* Only non-wired processes (e.g. UsbDeviceAudioPlayerService) need cross-process SRC state. */
    if (__atomic_load_n(&wired_report_engine,__ATOMIC_ACQUIRE) ||
        in_rate<=0 || out_rate<=0 || in_rate==out_rate) return;
    if (in_rate==__atomic_load_n(&last_in,__ATOMIC_RELAXED) &&
        out_rate==__atomic_load_n(&last_out,__ATOMIC_RELAXED) &&
        settings==__atomic_load_n(&last_set,__ATOMIC_RELAXED) &&
        now_ms-__atomic_load_n(&last_pub_ms,__ATOMIC_RELAXED)<500) return;
    if (!__sync_bool_compare_and_swap(&src_pub_busy,0,1)) return;
    saved_errno=errno;
    if (in_rate!=last_in || out_rate!=last_out || settings!=last_set || now_ms-last_pub_ms>=500) {
        len=snprintf(text,sizeof(text),"%d %d %d %lld\n",in_rate,out_rate,settings,now_ms);
        if (len>0 && (size_t)len<sizeof(text) &&
            write_atomic(SRC_STATE_FILE,SRC_STATE_FILE ".tmp",text,(size_t)len)) {
            __atomic_store_n(&last_in,in_rate,__ATOMIC_RELAXED);
            __atomic_store_n(&last_out,out_rate,__ATOMIC_RELAXED);
            __atomic_store_n(&last_set,settings,__ATOMIC_RELAXED);
            __atomic_store_n(&last_pub_ms,now_ms,__ATOMIC_RELAXED);
        }
    }
    __sync_lock_release(&src_pub_busy);
    errno=saved_errno;
}

static int parse_u64_field(const char **p, char sep, long long *out) {
    const char *s=*p;
    long long v=0;
    if (*s<'0' || *s>'9') return 0;
    while (*s>='0' && *s<='9') {
        if (v>900000000000000000LL) return 0;
        v=v*10+(*s++-'0');
    }
    if (sep ? (*s!=sep) : (*s!='\n' && *s!=0)) return 0;
    *p=sep ? s+1 : s;
    *out=v;
    return 1;
}

static int read_external_src(int *in_rate, int *out_rate, int *settings, long long *last_ms) {
    char text[64];
    const char *p=text;
    long long in_r=0, out_r=0, set=0, ms=0;
    if (!read_snapshot(SRC_STATE_FILE,text,sizeof(text))) return 0;
    if (!parse_u64_field(&p,' ',&in_r) || !parse_u64_field(&p,' ',&out_r) ||
        !parse_u64_field(&p,' ',&set) || !parse_u64_field(&p,0,&ms) ||
        in_r<=0 || out_r<=0 || ms<=0)
        return 0;
    *in_rate=(int)in_r;
    *out_rate=(int)out_r;
    *settings=(int)set;
    *last_ms=ms;
    return 1;
}

static void report_wired(dsp_engine *wired_engine, int usb_in) {
    static chain_report previous;
    static pthread_mutex_t report_lock=PTHREAD_MUTEX_INITIALIZER;
    static int usb_in_cached;
    dsp_chain_signal signal={0};
    long long now=dsp_chain_now_ms();
    int settings;
    pthread_mutex_lock(&report_lock);
    if (usb_in>=0) usb_in_cached=usb_in;
    signal.usb_in=usb_in_cached;
    read_pcm(&wired_pcm,&signal);
    read_sys_state(&signal.sys);
    srconv_get_chain_stats(&signal.src_in_rate,&signal.src_out_rate,&signal.src_last_ms,&settings);
    if (signal.src_in_rate<=0 || signal.src_last_ms<=0 || now<signal.src_last_ms ||
        now-signal.src_last_ms>=3000) {
        int ext_in=0, ext_out=0, ext_set=0;
        long long ext_ms=0;
        if (read_external_src(&ext_in,&ext_out,&ext_set,&ext_ms) &&
            now>=ext_ms && now-ext_ms<3000) {
            signal.src_in_rate=ext_in;
            signal.src_out_rate=ext_out;
            signal.src_last_ms=ext_ms;
            settings=ext_set;
        }
    }
    signal.src_engine=(dsp_resampler_mode)(settings&0xff);
    signal.src_phase=(dsp_resampler_phase)(settings>>8);
    publish_chain(CHAIN_WIRED_FILE,CHAIN_WIRED_FILE ".tmp",wired_engine,&signal,&previous);
    pthread_mutex_unlock(&report_lock);
}

static void report_wired_tick(dsp_engine *wired_engine) {
    /* Direct reports from Sony hooks reuse this worker's sample. */
    report_wired(wired_engine,usb_capture_running());
}

static void init(void) {
    const char *enable_hotkey;
    dsp_config c;
    engine=dsp_create(44100);
    if (!engine) return;
    dsp_config_init(&c);
    if (dsp_set_config(engine,&c)!=DSP_OK) return;
    watcher=dsp_config_watch_hook(config_path(),engine,1,reload_resampler,report_wired_tick);
    if (watcher) (void)dsp_config_poll(watcher);
    pthread_mutex_lock(&sys_lock);
    update_sony_eq10(engine);
    __atomic_store_n(&wired_report_engine,engine,__ATOMIC_RELEASE);
    pthread_mutex_unlock(&sys_lock);
    enable_hotkey=getenv("CUSTOM_DSP_HOTKEY");
    if (enable_hotkey && strcmp(enable_hotkey,"1")==0)
        hotkey=dsp_hotkey_start(hotkey_toggle,NULL);
}

static dsp_chain_route pcm_route(void *pcm, int f) {
    const char *name;
    if (f==DSP_S24_LE || f==DSP_CHAIN_DSD) return DSP_CHAIN_USB;
    name=pcm_name ? pcm_name(pcm) : NULL;
    return name && (strcasestr(name,"usb") || strcasestr(name,"uac")) ? DSP_CHAIN_USB : DSP_CHAIN_WIRED;
}

static void configure(void *pcm) {
    void *params=NULL;
    unsigned int rate, channels;
    int f, valid;
    if (!pcm || configured_pcm==pcm) return;
    configured_pcm=NULL;
    sample_size=0;
    wired_rate=wired_channels=0;
    wired_format=DSP_CHAIN_UNKNOWN;
    wired_route=pcm_route(pcm,wired_format);
    if (!current || !alloc || !release || !get_rate || !get_channels || !get_format ||
        alloc(&params)!=0 || !params) return;
    valid=current(pcm,params)==0 && get_rate(params,&rate,NULL)==0 &&
        get_channels(params,&channels)==0 && get_format(params,&f)==0;
    release(params);
    if (!valid) return;
    wired_rate=rate;
    wired_channels=channels;
    switch (f) {
    case 2: wired_format=DSP_S16_LE; break;
    case 6: wired_format=DSP_S24_LE; break;
    case 32: wired_format=DSP_S24_3LE; break;
    case 10: wired_format=DSP_S32_LE; break;
    case 14: wired_format=DSP_FLOAT_LE; break;
    default: {
        const char *name=pcm_format_name ? pcm_format_name(f) : NULL;
        if (name ? strcmp(name,"DSD_U32_LE")==0 : (f==48 || f==50))
            wired_format=DSP_CHAIN_DSD;
        break;
    }
    }
    if (wired_format==DSP_S24_LE || wired_format==DSP_CHAIN_DSD) wired_route=DSP_CHAIN_USB;
    if (channels!=2 || wired_format==DSP_CHAIN_UNKNOWN || wired_format==DSP_CHAIN_DSD) {
        configured_pcm=pcm;
        return;
    }
    format=(dsp_format)wired_format;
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
        wired_rate=sample_rate;
        wired_channels=pcm_channels;
        wired_format=pcm_format;
        wired_route=pcm_route(pcm,pcm_format);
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

static int pcm_is_direct(void *pcm, pcm_name_fn name_fn) {
    const char *name=name_fn ? name_fn(pcm) : NULL;
    return !name || strstr(name,",4")!=NULL;
}

int snd_pcm_hw_params_set_period_time_near(void *pcm, void *params, unsigned int *val, int *dir) {
    hw_set_time_fn set_period;
    pcm_stream_fn stream_fn;
    pcm_name_fn name_fn;
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    set_period=real_set_period_time_near;
    stream_fn=pcm_stream;
    name_fn=pcm_name;
    pthread_mutex_unlock(&hook_lock);
    if (!set_period) return -ENOSYS;
    if (pcm && val && stream_fn) {
        int stream=stream_fn(pcm);
        if (stream==0) {
            unsigned int cap=pcm_is_direct(pcm,name_fn) ?
                LOW_LATENCY_DIRECT_PER_US : LOW_LATENCY_PLAYBACK_PER_US;
            if (*val>cap) *val=cap;
        } else if (stream==1 && *val>LOW_LATENCY_CAPTURE_PER_US &&
                 *val<=LOW_LATENCY_CAPTURE_PCM_MAX_US) {
            *val=LOW_LATENCY_CAPTURE_PER_US;
        }
    }
    return set_period(pcm,params,val,dir);
}

int snd_pcm_hw_params_set_buffer_time_near(void *pcm, void *params, unsigned int *val, int *dir) {
    hw_set_time_fn set_buffer;
    pcm_stream_fn stream_fn;
    pcm_name_fn name_fn;
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    set_buffer=real_set_buffer_time_near;
    stream_fn=pcm_stream;
    name_fn=pcm_name;
    pthread_mutex_unlock(&hook_lock);
    if (!set_buffer) return -ENOSYS;
    /* Only clamp playback; capture keeps its 500 ms overrun cushion. */
    if (pcm && val && stream_fn && stream_fn(pcm)==0) {
        unsigned int cap=pcm_is_direct(pcm,name_fn) ?
            LOW_LATENCY_DIRECT_BUF_US : LOW_LATENCY_PLAYBACK_BUF_US;
        if (*val>cap) *val=cap;
    }
    return set_buffer(pcm,params,val,dir);
}

int snd_pcm_sw_params_set_start_threshold(void *pcm, void *swparams, snd_pcm_uframes_t val) {
    sw_set_frames_fn set_start;
    pcm_stream_fn stream_fn;
    snd_pcm_uframes_t period=0, buffer=0;
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    set_start=real_sw_set_start_threshold;
    stream_fn=pcm_stream;
    if (pcm && pcm==latency_pcm) {
        period=latency_period;
        buffer=latency_buffer;
    }
    pthread_mutex_unlock(&hook_lock);
    if (!set_start) return -ENOSYS;
    if (pcm && stream_fn && stream_fn(pcm)==0 && period>0 && buffer>=2*period) {
        snd_pcm_uframes_t target=2*period;
        if (val>target) val=target;
    }
    return set_start(pcm,swparams,val);
}

int snd_pcm_hw_params(void *pcm, void *params) {
    hw_fn write_params;
    hw_get_frames_fn get_per;
    hw_get_buf_frames_fn get_buf;
    pcm_stream_fn stream_fn;
    int result;
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    write_params=real_hw_params;
    get_per=get_period_size;
    get_buf=get_buffer_size;
    stream_fn=pcm_stream;
    if (pcm==configured_pcm) configured_pcm=NULL;
    if (pcm==latency_pcm) { latency_pcm=NULL; latency_period=latency_buffer=0; }
    pthread_mutex_unlock(&hook_lock);
    if (!write_params) return -ENOSYS;
    result=write_params(pcm,params);
    if (result==0 && pcm && params && stream_fn && stream_fn(pcm)==0 && get_per && get_buf) {
        snd_pcm_uframes_t per=0, buf=0;
        if (get_per(params,&per,NULL)==0 && get_buf(params,&buf)==0 && per>0 && buf>per) {
            pthread_mutex_lock(&hook_lock);
            latency_pcm=pcm;
            latency_period=per;
            latency_buffer=buf;
            pthread_mutex_unlock(&hook_lock);
        }
    }
    return result;
}

int snd_pcm_close(void *pcm) {
    close_fn close_pcm;
    pthread_mutex_lock(&hook_lock);
    resolve_alsa();
    close_pcm=real_close;
    if (pcm==configured_pcm) configured_pcm=NULL;
    if (pcm==latency_pcm) { latency_pcm=NULL; latency_period=latency_buffer=0; }
    pthread_mutex_unlock(&hook_lock);
    return close_pcm ? close_pcm(pcm) : -ENOSYS;
}

snd_pcm_sframes_t snd_pcm_writei(void *pcm, const void *buffer, snd_pcm_uframes_t frames) {
    snd_pcm_sframes_t total=0;
    dsp_chain_path last_path=DSP_CHAIN_PERFECT;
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
    if (!sample_size) {
        unsigned int rate=wired_rate, channels=wired_channels;
        int pcm_format=wired_format;
        dsp_chain_route route=wired_route;
        pthread_mutex_unlock(&hook_lock);
        total=real_write(pcm,buffer,frames);
        if (total>0) record_pcm(&wired_pcm,rate,channels,pcm_format,route,
                                pcm_format==DSP_CHAIN_DSD ? DSP_CHAIN_DSD_PATH : DSP_CHAIN_PERFECT);
        return total;
    }
    while (offset<frames) {
        snd_pcm_sframes_t result;
        dsp_chain_path path=DSP_CHAIN_PERFECT;
        const unsigned char *part=input+offset*sample_size*2;
        chunk=frames-offset; if (chunk>4096) chunk=4096;
        result=real_write(pcm,dsp_process_with_path(engine,format,part,scratch,chunk,&path)==DSP_OK ? scratch : part,chunk);
        if (result<0) {
            if (!total) total=result;
            break;
        }
        if (result>0) last_path=path;
        offset+=(size_t)result; total+=result;
        if ((size_t)result<chunk) break;
    }
    if (total>0) record_pcm(&wired_pcm,wired_rate,wired_channels,wired_format,wired_route,last_path);
    pthread_mutex_unlock(&hook_lock);
    return total;
}
#else
int dsp_alsa_configure(void *pcm, dsp_format format, unsigned int rate, unsigned int channels) { (void)pcm; (void)format; (void)rate; (void)channels; return DSP_ERROR; }
int dsp_alsa_set_direct_source(int direct) { (void)direct; return DSP_ERROR; }
int dsp_alsa_set_native_dsd(int native) { (void)native; return DSP_ERROR; }
int dsp_alsa_toggle_bypass(void) { return DSP_ERROR; }
#endif

/*
 * Fix Sony libSoundServiceFw.so dc_phase_linearizer_proc_CortexA7_ASM bug:
 * stock NEON assembly filters interleaved stereo (L0 R0 L1 R1 ...) as a single
 * mono stream with 6 shared state floats (vext #3 + adjacent vmls recursion),
 * causing 2x cutoff shift on in-phase audio, near-bypass on out-of-phase audio,
 * low-frequency L/R crosstalk, and +/-0.5 DC leakage on one-sided DC.
 * Maintain independent L/R filter state (8 doubles per instance) keyed by the
 * caller's state struct pointer without overflowing Sony's fixed +0x3c layout.
 */
#define DCPL_MAX_INSTANCES 8
#define DCPL_CLAMP_MAX 2147483392.0
#define DCPL_CLAMP_MIN (-2147483648.0)

typedef struct {
    const void *key;
    /* Per channel: previous input, then the previous output of each stage.
       A stage's previous input is the previous output of the stage before it. */
    double prev[2][4];
} dcpl_stereo_slot_t;

static dcpl_stereo_slot_t dcpl_slots[DCPL_MAX_INSTANCES];
static unsigned int dcpl_next_evict = 0;
static volatile int dcpl_lock = 0;

static void dcpl_acquire(void) {
    while (__sync_lock_test_and_set(&dcpl_lock, 1)) { }
}

static void dcpl_release(void) {
    __sync_lock_release(&dcpl_lock);
}

static dcpl_stereo_slot_t *dcpl_find_or_alloc_locked(const void *state) {
    int i;
    int free_idx = -1;
    for (i = 0; i < DCPL_MAX_INSTANCES; ++i) {
        if (dcpl_slots[i].key == state) return &dcpl_slots[i];
        if (free_idx < 0 && dcpl_slots[i].key == NULL) free_idx = i;
    }
    if (free_idx < 0) {
        free_idx = (int)(dcpl_next_evict++ % DCPL_MAX_INSTANCES);
    }
    memset(&dcpl_slots[free_idx], 0, sizeof(dcpl_slots[free_idx]));
    dcpl_slots[free_idx].key = state;
    return &dcpl_slots[free_idx];
}

int dc_phase_linearizer_reset(void *state) {
    int i;
    if (!state) return 0;
    /* Keep stock +0x24..+0x38 zeroed in case anything inspects it. */
    memset((unsigned char *)state + 0x24, 0, 6U * sizeof(float));
    dcpl_acquire();
    for (i = 0; i < DCPL_MAX_INSTANCES; ++i) {
        if (dcpl_slots[i].key == state) {
            memset(dcpl_slots[i].prev, 0, sizeof(dcpl_slots[i].prev));
            break;
        }
    }
    dcpl_release();
    return 0;
}

static int32_t dcpl_clamp(double y) {
    if (y < DCPL_CLAMP_MIN) y = DCPL_CLAMP_MIN;
    else if (y > DCPL_CLAMP_MAX) y = DCPL_CLAMP_MAX;
    return (int32_t)y;
}

int dc_phase_linearizer_proc_CortexA7_ASM(void *state, const int32_t *in, int32_t *out, int frames) {
    const float *c;
    double a10, b00, b10, a11, b01, b11, a12, b02, b12;
    double prev[2][4];
    double l0, l1, l2, l3, r0, r1, r2, r3;
    dcpl_stereo_slot_t *slot;
    int f;

    if (frames <= 0 || !state || !in || !out) return 1;

    c = (const float *)state;
    a10 = (double)c[0]; b00 = (double)c[1]; b10 = (double)c[2];
    a11 = (double)c[3]; b01 = (double)c[4]; b11 = (double)c[5];
    a12 = (double)c[6]; b02 = (double)c[7]; b12 = (double)c[8];

    dcpl_acquire();
    slot = dcpl_find_or_alloc_locked(state);
    memcpy(prev, slot->prev, sizeof(prev));
    dcpl_release();
    l0 = prev[0][0]; l1 = prev[0][1]; l2 = prev[0][2]; l3 = prev[0][3];
    r0 = prev[1][0]; r1 = prev[1][1]; r2 = prev[1][2]; r3 = prev[1][3];

    /* State stays in registers, and L/R alternate to hide VFP latency. */
    for (f = 0; f < frames; ++f) {
        double xl = (double)in[f * 2], xr = (double)in[f * 2 + 1];
        double yl0 = b00 * xl + b10 * l0 - a10 * l1;
        double yr0 = b00 * xr + b10 * r0 - a10 * r1;
        double yl1 = b01 * yl0 + b11 * l1 - a11 * l2;
        double yr1 = b01 * yr0 + b11 * r1 - a11 * r2;
        double yl2 = b02 * yl1 + b12 * l2 - a12 * l3;
        double yr2 = b02 * yr1 + b12 * r2 - a12 * r3;
        l0 = xl; l1 = yl0; l2 = yl1; l3 = yl2;
        r0 = xr; r1 = yr0; r2 = yr1; r3 = yr2;
        out[f * 2] = dcpl_clamp(yl2);
        out[f * 2 + 1] = dcpl_clamp(yr2);
    }

    prev[0][0] = l0; prev[0][1] = l1; prev[0][2] = l2; prev[0][3] = l3;
    prev[1][0] = r0; prev[1][1] = r1; prev[1][2] = r2; prev[1][3] = r3;
    dcpl_acquire();
    slot = dcpl_find_or_alloc_locked(state);
    memcpy(slot->prev, prev, sizeof(prev));
    dcpl_release();
    return 0;
}
