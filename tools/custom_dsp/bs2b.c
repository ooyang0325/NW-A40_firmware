#include "dsp_internal.h"

int dsp_cross_design(double *a, double *b, const dsp_crossfeed *config, unsigned int rate) {
    double fc, feed, x, g;
    if (!a || !b || !config || !rate) return DSP_ERROR;
    if (config->preset == DSP_CROSS_OFF) { *a = 0; *b = 0; return DSP_OK; }
    switch (config->preset) {
    case DSP_CROSS_DEFAULT: fc = 700.0; feed = 4.5; break;
    case DSP_CROSS_CHU_MOY: fc = 700.0; feed = 6.0; break;
    case DSP_CROSS_JAN_MEIER: fc = 650.0; feed = 9.5; break;
    case DSP_CROSS_CUSTOM: fc = config->cutoff_hz; feed = config->feed_db; break;
    default: return DSP_ERROR;
    }
    if (fc <= 0 || fc >= rate * 0.5 || feed < 0 || feed > 30) return DSP_ERROR;
    x = exp(-2.0 * DSP_PI * fc / rate);
    *a = x; g = dsp_db_to_linear(-feed);
    *b = g / (1.0+g);
    return DSP_OK;
}

void dsp_cross_process(dsp_runtime *runtime, double *l, double *r) {
    double al, ar, l0, r0, low_l, low_r, gain;
    if (!runtime->cross_enabled) return;
    l0 = *l; r0 = *r; al = runtime->cross[0].a; ar = runtime->cross[1].a;
    low_l = runtime->cross[0].a = runtime->cross_a*al+(1.0-runtime->cross_a)*l0;
    low_r = runtime->cross[1].a = runtime->cross_a*ar+(1.0-runtime->cross_a)*r0;
    gain = runtime->cross_b;
    *l = l0-gain*low_l+gain*low_r;
    *r = r0-gain*low_r+gain*low_l;
}
