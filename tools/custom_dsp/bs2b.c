#include "dsp_internal.h"

int dsp_cross_parameters(const dsp_crossfeed *config, double *cutoff, double *feed) {
    switch (config->preset) {
    case DSP_CROSS_OFF: *cutoff = 0; *feed = 0; break;
    case DSP_CROSS_DEFAULT: *cutoff = 700.0; *feed = 4.5; break;
    case DSP_CROSS_CHU_MOY: *cutoff = 700.0; *feed = 6.0; break;
    case DSP_CROSS_JAN_MEIER: *cutoff = 650.0; *feed = 9.5; break;
    case DSP_CROSS_CUSTOM: *cutoff = config->cutoff_hz; *feed = config->feed_db; break;
    default: return DSP_ERROR;
    }
    return DSP_OK;
}

int dsp_cross_design(double *a, double *b, const dsp_crossfeed *config, unsigned int rate) {
    double fc, feed, x, g;
    if (!a || !b || !config || !rate) return DSP_ERROR;
    if (config->preset == DSP_CROSS_OFF) { *a = 0; *b = 0; return DSP_OK; }
    if (dsp_cross_parameters(config,&fc,&feed)!=DSP_OK) return DSP_ERROR;
    if (fc <= 0 || fc >= rate * 0.5 || feed < 0 || feed > 30) return DSP_ERROR;
    x = exp(-2.0 * DSP_PI * fc / rate);
    *a = x; g = dsp_db_to_linear(-feed);
    *b = g / (1.0+g);
    return DSP_OK;
}
