#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "chain_telemetry.h"
#include "dsp_internal.h"
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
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

enum sys_module {
    SYS_NONE, SYS_DIRECT, SYS_CLEAR, SYS_EQ10, SYS_EQ6, SYS_TONE, SYS_EQ_SELECT,
    SYS_DSEE_AI, SYS_DSEE_CUSTOM, SYS_DSEE_LEGACY, SYS_DC, SYS_NORM, SYS_VINYL,
    SYS_VPT, SYS_DISABLE, SYS_REENABLE
};
enum sys_key { SYS_BARE, SYS_MODE, SYS_TYPE, SYS_BAND, SYS_VALUE, SYS_IGNORE };

static const char *const sys_eq[]={"Off","10-Band EQ","6-Band EQ","Tone Control"};
static const char *const sys_dc[]={"On","Type A Low","Type A Std","Type A High",
                                  "Type B Low","Type B Std","Type B High",
                                  "Type C Low","Type C Std","Type C High"};
static const char *const sys_vinyl[]={"On","Standard","Arm","Turntable","Surface"};
static const char *const sys_vpt[]={"On","Studio","Club","Concert Hall","Matrix"};
static const char *const sys_dsee_hx[]={"Off","DSEE HX","DSEE HX (Standard)","DSEE HX (Female)",
    "DSEE HX (Male)","DSEE HX (Percussion)","DSEE HX (Strings)"};

static int token_is(const char *token, size_t len, const char *word) {
    size_t i;
    for (i=0;i<len && word[i];++i) {
        unsigned char c=(unsigned char)token[i];
        if (c>='A' && c<='Z') c=(unsigned char)(c-'A'+'a');
        if (c!=(unsigned char)word[i]) return 0;
    }
    return i==len && !word[i];
}

static int sys_delimiter(char c) {
    return c==':' || c=='=' || c==';' || c==',' || c==' ' || (c>='\t' && c<='\r');
}

static void sys_select_mode(dsp_sys_mode *mode, int toggle, int selected) {
    /* Zero means unseen; -1 retains the selection while explicitly off. */
    if (selected) mode->selected=selected;
    if (toggle) mode->enabled=toggle;
}

int dsp_sys_eq10_enabled(const dsp_sys_state *state) {
    return state->eq.enabled>0 && state->eq.selected==1 && !state->effects_disabled;
}

static int parse_eq10_step(const char *token, size_t len, int *step) {
    int sign=1, n=0;
    if (len && (*token=='-' || *token=='+')) {
        sign=*token++=='-' ? -1 : 1;
        --len;
    }
    if (!len || len>2) return 0;
    while (len--) {
        if (*token<'0' || *token>'9') return 0;
        n=n*10+(*token++-'0');
    }
    if (n>DSP_SONY_EQ10_MAX_STEP) return 0;
    *step=sign*n;
    return 1;
}

void dsp_sys_parse_param(dsp_sys_state *state, const char *param) {
    static const char *const modules[]={NULL,"sourcedirect","clearaudioplus","eq10band",
        "eq6band","eqtone","selectusingeq","dseeai","dseehxcustom","dseehxlegacy",
        "dcphaselinear","dynamicnormalizer","vinylizer","vpt","disablesoundeffects",
        "reenablesoundeffects"};
    static const char *const hx_names[]={"standard","female","male","percussion","strings"};
    static const char *const vinyl_names[]={"standard","arm","turntable","surface"};
    static const char *const vpt_names[]={"studio","club","concert","matrix"};
    int module=SYS_NONE, band=-1, step=0, have_step=0;
    enum sys_key key=SYS_BARE;
    size_t i;
    if (!state) return;
    state->seen=1;
    if (!param) param="";
    for (i=0;i<DSP_SYS_PARAM_MAX && param[i];++i) {
        unsigned char c=(unsigned char)param[i];
        state->last_param[i]=c>=32 && c<=126 ? (char)c : ' ';
    }
    state->last_param[i]=0;
    while (*param) {
        const char *tok, *after;
        size_t len;
        int next, number, toggle=0, selected=0;
        if (sys_delimiter(*param)) {
            ++param;
            continue;
        }
        tok=param;
        while (*param && !sys_delimiter(*param)) ++param;
        len=(size_t)(param-tok);
        if (key==SYS_IGNORE) { key=SYS_BARE; continue; }
        for (next=SYS_DIRECT;next<=SYS_REENABLE;++next)
            if (token_is(tok,len,modules[next])) break;
        if (module==SYS_EQ_SELECT && next>=SYS_EQ10 && next<=SYS_TONE) {
            sys_select_mode(&state->eq,1,next-SYS_EQ10+1);
            key=SYS_BARE;
            continue;
        }
        if (next<=SYS_REENABLE || token_is(tok,len,"filter")) {
            module=next<=SYS_REENABLE ? next : SYS_NONE;
            band=-1;
            have_step=0;
            key=SYS_BARE;
            if (module==SYS_DISABLE || module==SYS_REENABLE)
                state->effects_disabled=module==SYS_DISABLE;
            continue;
        }
        if (module==SYS_NONE) continue;
        if (module==SYS_EQ10) {
            if (token_is(tok,len,"band")) { key=SYS_BAND; continue; }
            if (token_is(tok,len,"value")) { key=SYS_VALUE; continue; }
            if (key==SYS_BAND || key==SYS_VALUE) {
                if (key==SYS_BAND)
                    band=len==1 && *tok>='0' && *tok<='9' ? *tok-'0' : -1;
                else
                    have_step=parse_eq10_step(tok,len,&step);
                if (band>=0 && have_step) {
                    state->eq10_steps[band]=step;
                    band=-1;
                    have_step=0;
                }
                key=SYS_BARE;
                continue;
            }
        }
        if (token_is(tok,len,"mode")) { key=SYS_MODE; continue; }
        if (token_is(tok,len,"type") || token_is(tok,len,"filtertype") ||
            token_is(tok,len,"preset")) { key=SYS_TYPE; continue; }
        after=param;
        while (*after==' ' || (*after>='\t' && *after<='\r')) ++after;
        if (key==SYS_BARE && *after=='=') { key=SYS_IGNORE; continue; }
        number=len==1 && *tok>='0' && *tok<='9' ? *tok-'0' : -1;
        if (token_is(tok,len,"on")) toggle=1;
        if (token_is(tok,len,"off")) toggle=-1;
        /* For mode-based effects, a keyed number is a selection, not an on/off flag. */
        if (!toggle && key!=SYS_TYPE && (key==SYS_BARE || module==SYS_DIRECT ||
            module==SYS_CLEAR || (module>=SYS_EQ10 && module<=SYS_DSEE_AI) ||
            module==SYS_DSEE_LEGACY ||
            module==SYS_NORM) && (number==0 || number==1))
            toggle=number ? 1 : -1;
        switch (module) {
        case SYS_DIRECT: if (toggle) state->direct_source=toggle>0; break;
        case SYS_CLEAR: if (toggle) state->clearaudio=toggle>0; break;
        case SYS_NORM: if (toggle) state->dyn_norm=toggle>0; break;
        case SYS_EQ10:
        case SYS_EQ6:
        case SYS_TONE:
            if (toggle) sys_select_mode(&state->eq,toggle,toggle>0 ? module-SYS_EQ10+1 : 0);
            break;
        case SYS_EQ_SELECT:
            if (toggle) sys_select_mode(&state->eq,toggle,0);
            break;
        case SYS_DSEE_CUSTOM:
        case SYS_DSEE_LEGACY:
        case SYS_DSEE_AI:
            if (module!=SYS_DSEE_AI) {
                if (!toggle && number>=0 && number<5) selected=number+1;
                for (i=0;i<sizeof(hx_names)/sizeof(*hx_names);++i)
                    if (token_is(tok,len,hx_names[i])) selected=(int)i+1;
                if (selected) {
                    state->dsee_hx_mode[module-SYS_DSEE_CUSTOM]=selected;
                    if (!state->dsee || state->dsee==SYS_DSEE_CUSTOM ||
                        state->dsee==SYS_DSEE_LEGACY) state->dsee=module;
                }
            }
            if (toggle>0) state->dsee=module;
            if (toggle<0 && (state->dsee==module ||
                (module!=SYS_DSEE_AI && state->dsee!=SYS_DSEE_AI) ||
                !state->dsee)) state->dsee=-module;
            break;
        case SYS_DC:
            /* Sony DcPhaseLinearizer filter types are 1-based (1=A Low .. 9=C High, 0=none). */
            if (!toggle && number>=1 && number<=9) selected=number;
            sys_select_mode(&state->dc_phase,toggle,selected);
            break;
        case SYS_VINYL:
        case SYS_VPT: {
            const char *const *names=module==SYS_VINYL ? vinyl_names : vpt_names;
            if (!toggle) {
                /* Sony Vinylizer types are 1-based (1=Standard..4=Surface); VPT is 0-based (0..3). */
                if (module==SYS_VINYL && number>=1 && number<=4) selected=number;
                else if (module==SYS_VPT && number>=0 && number<4) selected=number+1;
            }
            for (i=0;i<4;++i)
                if (token_is(tok,len,names[i])) selected=(int)i+1;
            sys_select_mode(module==SYS_VINYL ? &state->vinyl : &state->vpt,toggle,selected);
            break;
        }
        default: break;
        }
        key=SYS_BARE;
    }
}

static const char *sys_mode_name(dsp_sys_mode mode, const char *const *names, size_t count) {
    if (mode.enabled<=0) return "Off";
    return names[(unsigned int)mode.selected<count ? mode.selected : 0];
}

int dsp_sys_observe_dmpconfig(dsp_sys_state *state, int key, int value) {
    enum {
        DMP_DSEE_ONOFF=0x0b, DMP_DSEECUST_ONOFF=0x0c, DMP_DSEECUST_MODE=0x0d,
        DMP_VPT_ONOFF=0x0e, DMP_VPT_MODE=0x0f, DMP_DN_ONOFF=0x10,
        DMP_EQ6_ONOFF=0x11, DMP_EQ10_ONOFF=0x25, DMP_TONE_ONOFF=0x31,
        DMP_EQ_USE=0x38, DMP_DCLINEAR_ONOFF=0x39, DMP_DCLINEAR_FILTER=0x3a,
        DMP_CAPLUS_ONOFF=0x3b, DMP_SRCDIRECT_ONOFF=0x3c,
        DMP_DSEEAI_ONOFF=0xfb, DMP_VINYL_ONOFF=0xfc, DMP_VINYL_TYPE=0xfd
    };
    int eq_idx=-1, sel=0;
    if (!state) return 0;
    switch (key) {
    case DMP_SRCDIRECT_ONOFF: state->direct_source=value!=0; break;
    case DMP_CAPLUS_ONOFF: state->clearaudio=value!=0; break;
    case DMP_DN_ONOFF: state->dyn_norm=value!=0; break;
    case DMP_DCLINEAR_ONOFF: sys_select_mode(&state->dc_phase,value ? 1 : -1,0); break;
    case DMP_DCLINEAR_FILTER:
        if (value>=1 && value<=9) sys_select_mode(&state->dc_phase,0,value);
        else if (value==0) state->dc_phase.selected=0;
        break;
    case DMP_VINYL_ONOFF: sys_select_mode(&state->vinyl,value ? 1 : -1,0); break;
    case DMP_VINYL_TYPE:
        if (value>=1 && value<=4) sys_select_mode(&state->vinyl,0,value);
        else if (value==0) state->vinyl.selected=0;
        break;
    case DMP_VPT_ONOFF: sys_select_mode(&state->vpt,value ? 1 : -1,0); break;
    case DMP_VPT_MODE:
        if (value>=0 && value<4) sys_select_mode(&state->vpt,0,value+1);
        break;
    case DMP_DSEEAI_ONOFF:
        if (value) state->dsee=SYS_DSEE_AI;
        else if (state->dsee==SYS_DSEE_AI || !state->dsee) state->dsee=-SYS_DSEE_AI;
        break;
    case DMP_DSEE_ONOFF:
        if (value) state->dsee=SYS_DSEE_LEGACY;
        else if (state->dsee==SYS_DSEE_LEGACY) state->dsee=-SYS_DSEE_LEGACY;
        break;
    case DMP_DSEECUST_ONOFF:
        if (value) state->dsee=SYS_DSEE_CUSTOM;
        else if (state->dsee==SYS_DSEE_CUSTOM) state->dsee=-SYS_DSEE_CUSTOM;
        break;
    case DMP_DSEECUST_MODE:
        if (value>=0 && value<5) state->dsee_hx_mode[0]=value+1;
        break;
    case DMP_EQ_USE:
        /* Sony SS_EQ_USE: 1=6-Band EQ, 2=10-Band EQ, 3=Tone Control. */
        if (value==2) sel=1;
        else if (value==1) sel=2;
        else if (value==3) sel=3;
        if (sel) {
            state->eq.selected=sel;
            if (state->eq_on[sel-1]) state->eq.enabled=state->eq_on[sel-1];
        }
        break;
    case DMP_EQ10_ONOFF: eq_idx=0; break;
    case DMP_EQ6_ONOFF: eq_idx=1; break;
    case DMP_TONE_ONOFF: eq_idx=2; break;
    default: return 0;
    }
    if (eq_idx>=0) {
        int toggle=value ? 1 : -1;
        state->eq_on[eq_idx]=toggle;
        if (state->eq.selected==eq_idx+1 || (!state->eq.selected && toggle>0))
            sys_select_mode(&state->eq,toggle,state->eq.selected ? 0 : eq_idx+1);
    }
    state->seen=1;
    return 1;
}

static int take_literal(const char **input, const char *literal) {
    size_t len=strlen(literal);
    if (strncmp(*input,literal,len)!=0) return 0;
    *input+=len;
    return 1;
}

static int take_bool(const char **input, const char *key) {
    return take_literal(input,key) &&
        (take_literal(input,"true") || take_literal(input,"false"));
}

static int take_eq10_db(const char **input) {
    int i;
    if (!take_literal(input,",\"sys_eq10_db\":[")) return 0;
    for (i=0;i<DSP_SONY_EQ10_BANDS;++i) {
        int ten;
        (void)take_literal(input,"-");
        ten=take_literal(input,"10");
        if (!ten) {
            if (**input<'0' || **input>'9') return 0;
            ++*input;
        }
        if (!take_literal(input,".0") && (ten || !take_literal(input,".5"))) return 0;
        if (!take_literal(input,i+1==DSP_SONY_EQ10_BANDS ? "]" : ",")) return 0;
    }
    return 1;
}

static int take_label(const char **input, const char *key, const char *const *labels,
                      size_t count, const char *extra) {
    size_t i;
    if (!take_literal(input,key)) return 0;
    for (i=0;i<=count;++i) {
        const char *value=*input;
        const char *label=i<count ? labels[i] : extra;
        if (label && take_literal(&value,label) && take_literal(&value,"\"")) {
            *input=value;
            return 1;
        }
    }
    return 0;
}

/* The Bluetooth worker consumes the wired service's public telemetry, not raw commands. */
const char *dsp_sys_observed_json_tail(const char *json) {
    const char *tail=json ? strstr(json,",\"sys_seen\":true") : NULL, *p=tail;
    size_t len=0;
    if (!tail || !take_literal(&p,",\"sys_seen\":true") ||
        !take_bool(&p,",\"sys_direct_source\":") || !take_bool(&p,",\"sys_clearaudio\":") ||
        !take_bool(&p,",\"sys_eq_enabled\":") ||
        !take_label(&p,",\"sys_eq_type\":\"",sys_eq,sizeof(sys_eq)/sizeof(*sys_eq),NULL) ||
        !take_eq10_db(&p) ||
        !take_label(&p,",\"sys_dsee\":\"",sys_dsee_hx,sizeof(sys_dsee_hx)/sizeof(*sys_dsee_hx),"DSEE AI") ||
        !take_label(&p,",\"sys_dc_phase\":\"",sys_dc,sizeof(sys_dc)/sizeof(*sys_dc),"Off") ||
        !take_bool(&p,",\"sys_dyn_norm\":") ||
        !take_label(&p,",\"sys_vinyl\":\"",sys_vinyl,sizeof(sys_vinyl)/sizeof(*sys_vinyl),"Off") ||
        !take_label(&p,",\"sys_vpt\":\"",sys_vpt,sizeof(sys_vpt)/sizeof(*sys_vpt),"Off") ||
        !take_bool(&p,",\"sys_effects_disabled\":") ||
        !take_literal(&p,",\"sys_last_param\":\"")) return NULL;
    while (*p!='"') {
        unsigned char c=(unsigned char)*p++;
        if (++len>DSP_SYS_PARAM_MAX || c<32 || c>126) return NULL;
        if (c=='\\' && !take_literal(&p,"\\") && !take_literal(&p,"\"")) return NULL;
    }
    return strcmp(p,"\"}\n")==0 ? tail : NULL;
}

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
    char last_param[2*DSP_SYS_PARAM_MAX+1];
    char eq10_db[DSP_SONY_EQ10_BANDS*6+1];
    size_t eq10_len=0;
    char preamp[32], manual[32], effective[32], cutoff_text[32], feed_text[32], balance[32];
    double gain=1, cutoff=0, feed=0;
    const char *decimal=localeconv()->decimal_point;
    int active, src_active, src_in, src_out, perfect, tuning_bands, len, i;
    if (!out || !size || !s || (unsigned int)s->route>=sizeof(routes)/sizeof(*routes) ||
        (unsigned int)s->path>=sizeof(paths)/sizeof(*paths) ||
        (unsigned int)s->src_engine>=sizeof(engines)/sizeof(*engines)) return DSP_ERROR;
    if (dsp_chain_config(engine,&c,preset,&gain)!=DSP_OK) {
        dsp_config_init(&c);
        *preset=0;
    }
    active=s->last_audio_ms>0 && now_ms>=s->last_audio_ms && now_ms-s->last_audio_ms<3000;
    src_in=s->src_in_rate;
    src_out=s->src_out_rate;
    /* Sony Resampler::Configure() halves 8fs->4fs (384k->192k, 352.8k->176.4k) for SRConv. */
    if ((src_in==192000 && src_out==96000 && s->sample_rate==192000) ||
        (src_in==176400 && src_out==88200 && s->sample_rate==176400)) {
        src_in*=2;
        src_out*=2;
    }
    src_active=active && s->src_last_ms>0 && now_ms>=s->src_last_ms && now_ms-s->src_last_ms<3000 &&
        src_in>0 && src_out>0 && src_in!=src_out &&
        s->path!=DSP_CHAIN_DSD_PATH;
    perfect=active && !src_active && (s->path==DSP_CHAIN_PERFECT || s->path==DSP_CHAIN_DSD_PATH);
    (void)dsp_tuning_filters(c.tuning,&tuning_bands);
    (void)dsp_cross_parameters(&c.crossfeed,&cutoff,&feed);
    escape_preset(escaped,preset);
    escape_preset(last_param,s->sys.last_param);
    number(preamp,c.eq.preamp_db,decimal);
    number(manual,c.manual_preamp_db,decimal);
    number(effective,s->path>=DSP_CHAIN_PERFECT ? 0 : dsp_linear_to_db(gain),decimal);
    number(cutoff_text,cutoff,decimal);
    number(feed_text,feed,decimal);
    number(balance,c.balance,decimal);
    eq10_db[0]=0;
    for (i=0;i<DSP_SONY_EQ10_BANDS;++i) {
        int step=s->sys.eq10_steps[i];
        size_t rem=sizeof(eq10_db)-eq10_len;
        int n;
        if (step>DSP_SONY_EQ10_MAX_STEP) step=DSP_SONY_EQ10_MAX_STEP;
        if (step< -DSP_SONY_EQ10_MAX_STEP) step=-DSP_SONY_EQ10_MAX_STEP;
        n=snprintf(eq10_db+eq10_len,rem,
                   "%s%s%d.%d",i ? "," : "",step<0 ? "-" : "",abs(step)/2,(step%2) ? 5 : 0);
        if (n<0) break;
        if ((size_t)n>=rem) {
            eq10_len=sizeof(eq10_db)-1;
            break;
        }
        eq10_len+=(size_t)n;
    }
    len=snprintf(out,size,
        "{\"active\":%s,\"updated_ms\":%lld,\"route\":\"%s\",\"bt_codec\":\"%s\",\"usb_in\":%s,"
        "\"sample_rate\":%u,\"format\":\"%s\",\"channels\":%u,\"bit_perfect\":%s,"
        "\"dsp_path\":\"%s\",\"src_active\":%s,\"src_in_rate\":%d,\"src_out_rate\":%d,"
        "\"src_engine\":\"%s\",\"src_phase\":\"%s\",\"bypass\":%s,\"eq_enabled\":%s,"
        "\"eq_bands\":%d,\"preset\":\"%s\",\"tuning\":\"%s\",\"tuning_bands\":%d,"
        "\"auto_preamp\":%s,\"preamp_db\":%s,\"manual_preamp_db\":%s,\"effective_gain_db\":%s,"
        "\"crossfeed\":\"%s\",\"crossfeed_cutoff_hz\":%s,\"crossfeed_feed_db\":%s,"
        "\"replaygain\":\"%s\",\"balance_db\":%s,\"limiter\":%s,"
        "\"sys_seen\":%s,\"sys_direct_source\":%s,\"sys_clearaudio\":%s,"
        "\"sys_eq_enabled\":%s,\"sys_eq_type\":\"%s\",\"sys_eq10_db\":[%s],\"sys_dsee\":\"%s\","
        "\"sys_dc_phase\":\"%s\",\"sys_dyn_norm\":%s,\"sys_vinyl\":\"%s\",\"sys_vpt\":\"%s\","
        "\"sys_effects_disabled\":%s,\"sys_last_param\":\"%s\"}\n",
        json_bool(active),s->last_audio_ms,routes[active ? s->route : DSP_CHAIN_IDLE],
        active && s->route==DSP_CHAIN_BT ? codec_name(s->bt_codec) : "",
        json_bool(s->usb_in),
        s->sample_rate,format_name(s->format),s->channels,json_bool(perfect),paths[s->path],
        json_bool(src_active),src_in,src_out,engines[s->src_engine],
        s->src_phase==DSP_RESAMPLER_MIN_PHASE ? "Min Phase" : "Linear",
        json_bool(c.bypass),json_bool(c.eq.enabled),c.eq.count,escaped,tuning[c.tuning],tuning_bands,
        json_bool(c.eq.auto_preamp),preamp,manual,effective,crossfeed[c.crossfeed.preset],cutoff_text,
        feed_text,replaygain[c.replaygain.mode],balance,json_bool(c.limiter),
        json_bool(s->sys.seen),json_bool(s->sys.direct_source),json_bool(s->sys.clearaudio),
        json_bool(s->sys.eq.enabled>0),sys_eq[s->sys.eq.selected],eq10_db,
        s->sys.dsee==SYS_DSEE_AI ? "DSEE AI" : s->sys.dsee>0 ?
            sys_dsee_hx[1+s->sys.dsee_hx_mode[s->sys.dsee-SYS_DSEE_CUSTOM]] : "Off",
        sys_mode_name(s->sys.dc_phase,sys_dc,sizeof(sys_dc)/sizeof(*sys_dc)),
        json_bool(s->sys.dyn_norm),
        sys_mode_name(s->sys.vinyl,sys_vinyl,sizeof(sys_vinyl)/sizeof(*sys_vinyl)),
        sys_mode_name(s->sys.vpt,sys_vpt,sizeof(sys_vpt)/sizeof(*sys_vpt)),
        json_bool(s->sys.effects_disabled),last_param);
    return len<0 || (size_t)len>=size ? DSP_ERROR : len;
}
