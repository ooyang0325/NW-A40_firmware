#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "chain_telemetry.h"
#include "dsp_internal.h"
#include <locale.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#if defined(__arm__) && defined(__linux__)
extern int dsp_compat_clock_gettime(clockid_t, struct timespec *);
__asm__(".symver dsp_compat_clock_gettime,clock_gettime@GLIBC_2.4");
#define clock_gettime dsp_compat_clock_gettime
#endif

long long dsp_chain_now_ms(void) {
#ifdef _WIN32
    return (long long)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC,&ts)!=0) return 0;
    return (long long)ts.tv_sec*1000+ts.tv_nsec/1000000;
#endif
}

static const char *json_bool(int value) { return value ? "true" : "false"; }

static const char *format_name(int format) {
    switch (format) {
    case DSP_S16_LE: return "S16_LE";
    case DSP_S24_3LE:
    case DSP_S24_LE: return "S24_LE";
    case DSP_S32_LE: return "S32_LE";
    case DSP_FLOAT_LE: return "FLOAT_LE";
    case DSP_CHAIN_DSD: return "DSD_U32_LE";
    default: return "Unknown";
    }
}

static const char *codec_name(uint32_t codec) {
    switch (codec) {
    case 1: return "SBC";
    case 2: return "AAC";
    case 5: return "LDAC";
    case 6: return "aptX";
    case 7: return "aptX HD";
    default: return "";
    }
}

static void escape_preset(char *out, const char *in) {
    static const char hex[]="0123456789abcdef";
    while (*in) {
        unsigned char c=(unsigned char)*in++;
        if (c=='"' || c=='\\') {
            *out++='\\';
            *out++=(char)c;
        } else if (c<32) {
            memcpy(out,"\\u00",4);
            out[4]=hex[c>>4]; out[5]=hex[c&15];
            out+=6;
        } else {
            *out++=(char)c;
        }
    }
    *out=0;
}

static void number(char out[32], double value, const char *decimal) {
    char *point;
    if (!isfinite(value)) value=0;
    snprintf(out,32,"%.8g",value);
    if (*decimal && strcmp(decimal,".")!=0 && (point=strstr(out,decimal))!=NULL) {
        *point='.';
        memmove(point+1,point+strlen(decimal),strlen(point+strlen(decimal))+1);
    }
}

int dsp_format_chain_json(char *out, size_t size, dsp_engine *engine,
                          const dsp_chain_signal *s, long long now_ms) {
    static const char *const routes[]={"Idle","3.5mm Wired","USB DAC","Bluetooth A2DP"};
    static const char *const paths[]={"64-bit Biquad","ARMv7 NEON","Bit-Perfect","DSD Passthrough"};
    static const char *const tuning[]={"Off","WM1A","WM1Z","DMP-Z1"};
    static const char *const crossfeed[]={"Off","Default","Chu Moy","Jan Meier","Custom"};
    static const char *const replaygain[]={"Off","Track","Album"};
    static const char *const engines[]={"NEON","libsoxr HQ","libsoxr VHQ"};
    dsp_config c;
    char preset[DSP_PRESET_NAME_MAX+1], escaped[6*DSP_PRESET_NAME_MAX+1];
    char preamp[32], manual[32], effective[32], cutoff_text[32], feed_text[32], balance[32];
    double gain=1, cutoff=0, feed=0;
    const char *decimal=localeconv()->decimal_point;
    int active, src_active, perfect, tuning_bands, len;
    if (!out || !size || !s || (unsigned int)s->route>=sizeof(routes)/sizeof(*routes) ||
        (unsigned int)s->path>=sizeof(paths)/sizeof(*paths) ||
        (unsigned int)s->src_engine>=sizeof(engines)/sizeof(*engines)) return DSP_ERROR;
    if (dsp_chain_config(engine,&c,preset,&gain)!=DSP_OK) {
        dsp_config_init(&c);
        *preset=0;
    }
    active=s->last_audio_ms>0 && now_ms>=s->last_audio_ms && now_ms-s->last_audio_ms<3000;
    src_active=active && s->src_last_ms>0 && now_ms>=s->src_last_ms && now_ms-s->src_last_ms<3000 &&
        s->src_in_rate>0 && s->src_out_rate>0 && s->src_in_rate!=s->src_out_rate &&
        s->path!=DSP_CHAIN_DSD_PATH;
    perfect=active && !src_active && (s->path==DSP_CHAIN_PERFECT || s->path==DSP_CHAIN_DSD_PATH);
    (void)dsp_tuning_filters(c.tuning,&tuning_bands);
    (void)dsp_cross_parameters(&c.crossfeed,&cutoff,&feed);
    escape_preset(escaped,preset);
    number(preamp,c.eq.preamp_db,decimal);
    number(manual,c.manual_preamp_db,decimal);
    number(effective,s->path>=DSP_CHAIN_PERFECT ? 0 : dsp_linear_to_db(gain),decimal);
    number(cutoff_text,cutoff,decimal);
    number(feed_text,feed,decimal);
    number(balance,c.balance,decimal);
    len=snprintf(out,size,
        "{\"active\":%s,\"updated_ms\":%lld,\"route\":\"%s\",\"bt_codec\":\"%s\","
        "\"sample_rate\":%u,\"format\":\"%s\",\"channels\":%u,\"bit_perfect\":%s,"
        "\"dsp_path\":\"%s\",\"src_active\":%s,\"src_in_rate\":%d,\"src_out_rate\":%d,"
        "\"src_engine\":\"%s\",\"src_phase\":\"%s\",\"bypass\":%s,\"eq_enabled\":%s,"
        "\"eq_bands\":%d,\"preset\":\"%s\",\"tuning\":\"%s\",\"tuning_bands\":%d,"
        "\"auto_preamp\":%s,\"preamp_db\":%s,\"manual_preamp_db\":%s,\"effective_gain_db\":%s,"
        "\"crossfeed\":\"%s\",\"crossfeed_cutoff_hz\":%s,\"crossfeed_feed_db\":%s,"
        "\"replaygain\":\"%s\",\"balance_db\":%s,\"limiter\":%s}\n",
        json_bool(active),s->last_audio_ms,routes[active ? s->route : DSP_CHAIN_IDLE],
        active && s->route==DSP_CHAIN_BT ? codec_name(s->bt_codec) : "",
        s->sample_rate,format_name(s->format),s->channels,json_bool(perfect),paths[s->path],
        json_bool(src_active),s->src_in_rate,s->src_out_rate,engines[s->src_engine],
        s->src_phase==DSP_RESAMPLER_MIN_PHASE ? "Min Phase" : "Linear",
        json_bool(c.bypass),json_bool(c.eq.enabled),c.eq.count,escaped,tuning[c.tuning],tuning_bands,
        json_bool(c.eq.auto_preamp),preamp,manual,effective,crossfeed[c.crossfeed.preset],cutoff_text,
        feed_text,replaygain[c.replaygain.mode],balance,json_bool(c.limiter));
    return len<0 || (size_t)len>=size ? DSP_ERROR : len;
}
