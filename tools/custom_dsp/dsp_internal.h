#ifndef DSP_INTERNAL_H
#define DSP_INTERNAL_H

#include "custom_dsp.h"
#include <math.h>
#include <string.h>
#include "dsp_compat.h"

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#define DSP_HAVE_NEON 1
#else
#define DSP_HAVE_NEON 0
#endif

#define DSP_PI 3.14159265358979323846
#define DSP_PRESET_NAME_MAX 255
#define DSP_CONTENTS_DIR "/contents/WALKMAN/DSP"
#define DSP_DATA_DIR "/data/custom_dsp"
#define DSP_MAX_TUNING_BANDS 4
#define DSP_MAX_TOTAL_BANDS (DSP_MAX_BANDS + DSP_MAX_TUNING_BANDS + DSP_SONY_EQ10_BANDS)

typedef struct {
    double b0, b1, b2, a1, a2;
#if DSP_HAVE_NEON
    float b0f, b1f, b2f, a1f, a2f;
#endif
} dsp_biquad;
typedef struct { double d1, d2; } dsp_biquad_state;
#if DSP_HAVE_NEON
typedef struct { float d1[2], d2[2]; } dsp_biquad_state_f32;
#endif
typedef struct { double a, b; } dsp_bs2b_state;

typedef struct {
    dsp_biquad bands[DSP_MAX_TOTAL_BANDS];
    dsp_biquad_state state[DSP_MAX_TOTAL_BANDS][2];
#if DSP_HAVE_NEON
    dsp_biquad_state_f32 state_f[DSP_MAX_TOTAL_BANDS];
    int double_count;
    int neon_state;
#endif
    int active_count;
    double fixed_headroom_db;
    double gain[2];
    dsp_bs2b_state cross[2];
    double cross_a, cross_b;
    int cross_enabled;
    int limiter;
    double limiter_env;
    double limiter_release;
} dsp_runtime;

int dsp_biquad_design(dsp_biquad *b, const dsp_filter *filter, unsigned int rate);
double dsp_biquad_response(const dsp_biquad *b, double frequency, unsigned int rate);
const dsp_filter *dsp_tuning_filters(dsp_tuning_mode mode, int *count);
int dsp_cross_design(double *a, double *b, const dsp_crossfeed *config, unsigned int rate);
void dsp_tag_value(dsp_replaygain_tags *tags, const char *key, const char *value);
int dsp_config_text(const char *path, char **text);
int dsp_read_usb_to_bt(const char *path, int *enabled);
int dsp_read_ldac_24bit(const char *path, int *enabled);
int dsp_preset_name_valid(const char *name);
int dsp_config_equal(const dsp_config *a, const dsp_config *b);
int dsp_config_write(dsp_engine *engine, const dsp_config *config);
int dsp_parse_config_with_preset(const char *path, dsp_config *config, char *preset);
int dsp_config_write_preset(dsp_engine *engine, const dsp_config *config, const char *preset);
int dsp_chain_config(dsp_engine *engine, dsp_config *config, char *preset, double *gain);
int dsp_pcm_is_active(dsp_engine *engine);
int dsp_cross_parameters(const dsp_crossfeed *config, double *cutoff, double *feed);
dsp_config_watcher *dsp_config_watch_hook(const char *path, dsp_engine *engine, int presets,
                                         void (*on_reload)(const dsp_config *),
                                         void (*on_tick)(dsp_engine *));
int dsp_hook_get_resampler_mode(void);
int dsp_hook_get_resampler_phase(void);
void dsp_hook_publish_src(int in_rate, int out_rate, int settings, long long now_ms);

typedef struct {
    unsigned int edges;
    long long started_ms;
} dsp_hold_gesture;

int dsp_hold_gesture_update(dsp_hold_gesture *gesture, int value, long long event_ms);

#endif
