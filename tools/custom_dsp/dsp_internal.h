#ifndef DSP_INTERNAL_H
#define DSP_INTERNAL_H

#include "custom_dsp.h"
#include <math.h>
#include <string.h>
#include "dsp_compat.h"

#define DSP_PI 3.14159265358979323846
#define DSP_PRESET_NAME_MAX 255
#define DSP_CONTENTS_DIR "/contents/WALKMAN/DSP"
#define DSP_DATA_DIR "/data/custom_dsp"

typedef struct {
    double b0, b1, b2, a1, a2;
    float b0f, b1f, b2f, a1f, a2f;
} dsp_biquad;
typedef struct { double d1, d2; } dsp_biquad_state;
typedef struct { float d1[2], d2[2]; } dsp_biquad_state_f32;
typedef struct { double a, b; } dsp_bs2b_state;

typedef struct {
    dsp_biquad bands[DSP_MAX_BANDS];
    dsp_biquad_state state[DSP_MAX_BANDS][2];
    dsp_biquad bands_d[DSP_MAX_BANDS];
    dsp_biquad_state state_d[DSP_MAX_BANDS][2];
    dsp_biquad bands_f[DSP_MAX_BANDS];
    dsp_biquad_state_f32 state_f[DSP_MAX_BANDS];
    int active_count;
    int double_count;
    int float_count;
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
void dsp_biquad_process(const dsp_biquad *b, dsp_biquad_state *left, dsp_biquad_state *right, double *l, double *r);
int dsp_cross_design(double *a, double *b, const dsp_crossfeed *config, unsigned int rate);
void dsp_cross_process(dsp_runtime *runtime, double *l, double *r);
void dsp_tag_value(dsp_replaygain_tags *tags, const char *key, const char *value);
int dsp_config_text(const char *path, char **text);
int dsp_preset_name_valid(const char *name);
int dsp_config_equal(const dsp_config *a, const dsp_config *b);
int dsp_config_write(dsp_engine *engine, const dsp_config *config);

typedef struct {
    unsigned int edges;
    long long started_ms;
} dsp_hold_gesture;

int dsp_hold_gesture_update(dsp_hold_gesture *gesture, int value, long long event_ms);

#endif
