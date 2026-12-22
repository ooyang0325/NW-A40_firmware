#include "dsp_internal.h"

static double clamp_q(double q) { return q > 0.0 ? q : 0.7071067811865476; }

int dsp_biquad_design(dsp_biquad *b, const dsp_filter *f, unsigned int rate) {
    double a0, a, w, c, s, alpha, beta, q, g;
    if (!b || !f || !rate || f->frequency <= 0 || f->frequency >= rate * 0.5) return DSP_ERROR;
    q = clamp_q(f->q); w = 2.0 * DSP_PI * f->frequency / rate;
    c = cos(w); s = sin(w); alpha = s / (2.0 * q);
    g = pow(10.0, f->gain_db / 40.0); a = g; beta = 2.0 * sqrt(a) * alpha;
    if (f->type==DSP_LOW_SHELF || f->type==DSP_HIGH_SHELF) { alpha = s/2.0 * sqrt((a+1.0/a)*(1.0/q-1.0)+2.0); beta=2.0*sqrt(a)*alpha; }
    switch (f->type) {
    case DSP_PEAK:
        b->b0 = 1.0 + alpha * a; b->b1 = -2.0*c; b->b2 = 1.0-alpha*a;
        a0 = 1.0+alpha/a; b->a1 = -2.0*c; b->a2 = 1.0-alpha/a; break;
    case DSP_LOW_SHELF:
        b->b0 = a*((a+1.0)-(a-1.0)*c+beta);
        b->b1 = 2.0*a*((a-1.0)-(a+1.0)*c);
        b->b2 = a*((a+1.0)-(a-1.0)*c-beta);
        a0 = (a+1.0)+(a-1.0)*c+beta;
        b->a1 = -2.0*((a-1.0)+(a+1.0)*c);
        b->a2 = (a+1.0)+(a-1.0)*c-beta; break;
    case DSP_HIGH_SHELF:
        b->b0 = a*((a+1.0)+(a-1.0)*c+beta);
        b->b1 = -2.0*a*((a-1.0)+(a+1.0)*c);
        b->b2 = a*((a+1.0)+(a-1.0)*c-beta);
        a0 = (a+1.0)-(a-1.0)*c+beta;
        b->a1 = 2.0*((a-1.0)-(a+1.0)*c);
        b->a2 = (a+1.0)-(a-1.0)*c-beta; break;
    case DSP_LOW_PASS:
        b->b0 = (1.0-c)/2.0; b->b1 = 1.0-c; b->b2 = b->b0;
        a0 = 1.0+alpha; b->a1 = -2.0*c; b->a2 = 1.0-alpha; break;
    case DSP_HIGH_PASS:
        b->b0 = (1.0+c)/2.0; b->b1 = -(1.0+c); b->b2 = b->b0;
        a0 = 1.0+alpha; b->a1 = -2.0*c; b->a2 = 1.0-alpha; break;
    default: return DSP_ERROR;
    }
    b->b0 /= a0; b->b1 /= a0; b->b2 /= a0; b->a1 /= a0; b->a2 /= a0;
    return DSP_OK;
}

double dsp_biquad_response(const dsp_biquad *b, double frequency, unsigned int rate) {
    double w = 2.0 * DSP_PI * frequency / rate, c = cos(w), s = sin(w);
    double nr = b->b0+b->b1*c+b->b2*cos(2.0*w);
    double ni = -b->b1*s-b->b2*sin(2.0*w);
    double dr = 1.0+b->a1*c+b->a2*cos(2.0*w);
    double di = -b->a1*s-b->a2*sin(2.0*w);
    return sqrt((nr*nr+ni*ni)/(dr*dr+di*di));
}

void dsp_biquad_process(const dsp_biquad *b, dsp_biquad_state *left, dsp_biquad_state *right, double *l, double *r) {
    double x, y;
    /* ARMv7 NEON has no double arithmetic; the recurrence stays double. */
    x = *l; y = *r;
    *l = b->b0*x+left->d1;
    *r = b->b0*y+right->d1;
    left->d1 = b->b1*x-b->a1*(*l)+left->d2;
    right->d1 = b->b1*y-b->a1*(*r)+right->d2;
    left->d2 = b->b2*x-b->a2*(*l);
    right->d2 = b->b2*y-b->a2*(*r);
}

double dsp_eq_peak_db(const dsp_eq *eq, unsigned int rate) {
    double peak = 0.0, f, gain;
    int i, j, k, n;
    dsp_biquad b[DSP_MAX_BANDS];
    if (!eq || !eq->enabled || !rate) return 0.0;
    for (i = 0; i < eq->count && i < DSP_MAX_BANDS; ++i) {
        if (eq->filters[i].enabled && dsp_biquad_design(&b[i], &eq->filters[i], rate) != DSP_OK) return 0.0;
    }
    for (j = 0; j <= 2000+DSP_MAX_BANDS*3; ++j) {
        if (j<=2000) f = 20.0 * pow(1000.0, j / 2000.0);
        else {
            n=(j-2001)/3; i=(j-2001)%3;
            if (n>=eq->count || !eq->filters[n].enabled) continue;
            f=eq->filters[n].frequency;
            if (i==1) f*=1.0-0.25/eq->filters[n].q;
            if (i==2) f*=1.0+0.25/eq->filters[n].q;
            if (f<20 || f>20000) continue;
        }
        gain = 1.0;
        for (k = 0; k < eq->count && k < DSP_MAX_BANDS; ++k)
            if (eq->filters[k].enabled) gain *= dsp_biquad_response(&b[k], f, rate);
        if (gain > 0.0) { double db = dsp_linear_to_db(gain); if (db > peak) peak = db; }
    }
    return peak;
}

double dsp_eq_auto_preamp(const dsp_eq *eq, unsigned int rate) {
    return -dsp_eq_peak_db(eq, rate);
}
