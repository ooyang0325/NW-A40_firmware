#include "dsp_internal.h"

static double clamp_q(double q) { return q > 0.0 ? q : 0.7071067811865476; }

const dsp_filter *dsp_tuning_filters(dsp_tuning_mode mode, int *count) {
    static const dsp_filter tuning_bands[][DSP_MAX_TUNING_BANDS] = {
        {{0, DSP_PEAK, 0, 0, 0}},
        {{1, DSP_LOW_SHELF, 85, 0.8, 0.707}, {1, DSP_HIGH_SHELF, 8500, 0.6, 0.707}},
        {{1, DSP_LOW_SHELF, 105, 1.3, 0.65}, {1, DSP_PEAK, 240, 0.5, 0.9},
         {1, DSP_HIGH_SHELF, 10000, 0.4, 0.707}, {1, DSP_PEAK, 4200, -0.4, 1.4}},
        {{1, DSP_LOW_SHELF, 55, 1.0, 0.707}, {1, DSP_PEAK, 320, -0.3, 1.0},
         {1, DSP_PEAK, 3200, 0.5, 0.9}, {1, DSP_HIGH_SHELF, 12000, 0.8, 0.707}}
    };
    static const int counts[] = {0, 2, 4, 4};
    *count=counts[mode];
    return tuning_bands[mode];
}

int dsp_biquad_design(dsp_biquad *b, const dsp_filter *f, unsigned int rate) {
    double a0, a, w, c, s, alpha, beta, q, g;
    if (!b || !f || !rate || f->frequency <= 0 || f->frequency >= rate * 0.5) return DSP_ERROR;
    q = clamp_q(f->q); w = 2.0 * DSP_PI * f->frequency / rate;
    c = cos(w); s = sin(w); alpha = s / (2.0 * q);
    g = pow(10.0, f->gain_db / 40.0); a = g; beta = 2.0 * sqrt(a) * alpha;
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
#if DSP_HAVE_NEON
    b->b0f = (float)b->b0; b->b1f = (float)b->b1; b->b2f = (float)b->b2;
    b->a1f = (float)b->a1; b->a2f = (float)b->a2;
#endif
    return DSP_OK;
}

typedef struct { double c, s, c2, s2; } response_point;

static response_point response_at(double frequency, unsigned int rate) {
    double w = 2.0 * DSP_PI * frequency / rate;
    response_point p;
    p.c = cos(w); p.s = sin(w); p.c2 = cos(2.0*w); p.s2 = sin(2.0*w);
    return p;
}

static double biquad_magnitude(const dsp_biquad *b, const response_point *p) {
    double nr = b->b0+b->b1*p->c+b->b2*p->c2;
    double ni = -b->b1*p->s-b->b2*p->s2;
    double dr = 1.0+b->a1*p->c+b->a2*p->c2;
    double di = -b->a1*p->s-b->a2*p->s2;
    return sqrt((nr*nr+ni*ni)/(dr*dr+di*di));
}

double dsp_biquad_response(const dsp_biquad *b, double frequency, unsigned int rate) {
    response_point p = response_at(frequency,rate);
    return biquad_magnitude(b,&p);
}

double dsp_eq_peak_db(const dsp_eq *eq, unsigned int rate) {
    double peak = 1.0, f, gain;
    response_point p;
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
        /* The trigonometry depends only on frequency, so all bands share it. */
        p = response_at(f,rate);
        for (k = 0; k < eq->count && k < DSP_MAX_BANDS; ++k)
            if (eq->filters[k].enabled) gain *= biquad_magnitude(&b[k], &p);
        if (gain > peak) peak = gain;
    }
    return dsp_linear_to_db(peak);
}

double dsp_eq_auto_preamp(const dsp_eq *eq, unsigned int rate) {
    return -dsp_eq_peak_db(eq, rate);
}
