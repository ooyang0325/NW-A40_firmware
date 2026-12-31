#ifndef CHAIN_TELEMETRY_H
#define CHAIN_TELEMETRY_H

#include "custom_dsp.h"

enum { DSP_CHAIN_UNKNOWN=-1, DSP_CHAIN_DSD=DSP_S24_LE+1 };
typedef enum { DSP_CHAIN_IDLE, DSP_CHAIN_WIRED, DSP_CHAIN_USB, DSP_CHAIN_BT } dsp_chain_route;
typedef enum { DSP_CHAIN_DOUBLE, DSP_CHAIN_NEON, DSP_CHAIN_PERFECT, DSP_CHAIN_DSD_PATH } dsp_chain_path;

enum { DSP_SYS_PARAM_MAX=96 };
enum { DSP_SONY_EQ10_MAX_STEP=20 };
typedef struct {
    int enabled, selected;
} dsp_sys_mode;

typedef struct {
    int seen, direct_source, clearaudio, dyn_norm, effects_disabled;
    dsp_sys_mode eq, dc_phase, vinyl, vpt;
    int eq_on[3];
    int eq10_steps[DSP_SONY_EQ10_BANDS];
    int dsee;
    int dsee_hx_mode[2];
    char last_param[DSP_SYS_PARAM_MAX+1];
} dsp_sys_state;

typedef struct {
    dsp_chain_route route;
    dsp_chain_path path;
    uint32_t bt_codec;
    int usb_in;
    unsigned int sample_rate, channels;
    int format;
    long long last_audio_ms, src_last_ms;
    int src_in_rate, src_out_rate;
    dsp_resampler_mode src_engine;
    dsp_resampler_phase src_phase;
    dsp_sys_state sys;
} dsp_chain_signal;

void dsp_sys_parse_param(dsp_sys_state *state, const char *param);
int dsp_sys_observe_dmpconfig(dsp_sys_state *state, int key, int value);
int dsp_sys_eq10_enabled(const dsp_sys_state *state);
const char *dsp_sys_observed_json_tail(const char *json);
long long dsp_chain_now_ms(void);
int dsp_format_chain_json(char *out, size_t size, dsp_engine *engine,
                          const dsp_chain_signal *signal, long long now_ms);
int dsp_process_with_path(dsp_engine *engine, dsp_format format, const void *input,
                          void *output, size_t frames, dsp_chain_path *path);

#endif
