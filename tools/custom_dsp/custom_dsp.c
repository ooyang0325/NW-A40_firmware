#include "dsp_internal.h"
#include <stdlib.h>
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

#define DSP_SLOTS 4

struct dsp_slot {
    dsp_config config;
    dsp_runtime runtime;
};

struct dsp_engine {
    unsigned int rate;
    int published, active, previous, control_lock;
    int direct, native_dsd;
    struct dsp_slot slots[DSP_SLOTS];
    dsp_replaygain_tags tags;
    unsigned int fade_pos, fade_len;
    double last_l, last_r, last_active_l, last_active_r, anchor_l, anchor_r;
};

static int read_int(const int *v) { return __sync_fetch_and_add((int *)v,0); }
static void write_int(int *v, int n) { __sync_lock_test_and_set(v,n); }

double dsp_db_to_linear(double db) { return pow(10.0,db/20.0); }
double dsp_linear_to_db(double linear) { return linear>0 ? 20.0*log10(linear) : -120.0; }

void dsp_filter_init(dsp_filter *f) {
    if (f) { memset(f,0,sizeof(*f)); f->enabled=1; f->type=DSP_PEAK; f->frequency=1000; f->q=0.7071067811865476; }
}

void dsp_eq_init(dsp_eq *eq) {
    int i;
    if (!eq) return;
    memset(eq,0,sizeof(*eq)); eq->enabled=1; eq->auto_preamp=1;
    for (i=0;i<DSP_MAX_BANDS;++i) dsp_filter_init(&eq->filters[i]);
}

void dsp_config_init(dsp_config *c) {
    if (!c) return;
    memset(c,0,sizeof(*c)); dsp_eq_init(&c->eq); c->limiter=1;
    c->crossfeed.cutoff_hz=700; c->crossfeed.feed_db=4.5;
    c->replaygain.mode=DSP_RG_TRACK; c->replaygain.prevent_clipping=1;
}

int dsp_config_validate(const dsp_config *c) {
    int i;
    if (!c || c->eq.count<0 || c->eq.count>DSP_MAX_BANDS || c->eq.preamp_db < -60 || c->eq.preamp_db>60 ||
        c->manual_preamp_db < -60 || c->manual_preamp_db>60 || c->balance < -12 || c->balance>12 ||
        c->replaygain.fallback_db < -60 || c->replaygain.fallback_db>60 || c->replaygain.mode<DSP_RG_OFF ||
        c->replaygain.mode>DSP_RG_ALBUM) return DSP_ERROR;
    if (!isfinite(c->eq.preamp_db) || !isfinite(c->manual_preamp_db) || !isfinite(c->balance) || !isfinite(c->replaygain.fallback_db)) return DSP_ERROR;
    if (c->crossfeed.preset<DSP_CROSS_OFF || c->crossfeed.preset>DSP_CROSS_CUSTOM) return DSP_ERROR;
    if (c->crossfeed.preset==DSP_CROSS_CUSTOM && (c->crossfeed.cutoff_hz<=0 || c->crossfeed.feed_db<0 || c->crossfeed.feed_db>30 || !isfinite(c->crossfeed.cutoff_hz) || !isfinite(c->crossfeed.feed_db))) return DSP_ERROR;
    for (i=0;i<c->eq.count;++i) {
        const dsp_filter *f=&c->eq.filters[i];
        if (f->type<DSP_PEAK || f->type>DSP_HIGH_PASS || f->frequency<=0 || f->frequency>384000 ||
            f->q<=0 || f->q>100 || f->gain_db < -60 || f->gain_db>60) return DSP_ERROR;
        if (!isfinite(f->frequency) || !isfinite(f->q) || !isfinite(f->gain_db)) return DSP_ERROR;
    }
    return DSP_OK;
}

static void runtime_init(dsp_engine *e, struct dsp_slot *s, const dsp_config *c) {
    int i;
    dsp_runtime *r=&s->runtime;
    memset(r,0,sizeof(*r)); s->config=*c;
    for (i=0;i<c->eq.count;++i) {
        if (c->eq.enabled && c->eq.filters[i].enabled) {
            if (dsp_biquad_design(&r->bands[i],&c->eq.filters[i],e->rate)!=DSP_OK) { r->bands[i].b0=1; }
        } else r->bands[i].b0=1;
    }
    r->gain[0]=r->gain[1]=1;
    if (c->balance>0) r->gain[0]=dsp_db_to_linear(-c->balance);
    if (c->balance<0) r->gain[1]=dsp_db_to_linear(c->balance);
    r->limiter=c->limiter;
    r->limiter_env=0.0;
    r->limiter_release=e->rate ? exp(-1.0/(0.050*e->rate)) : 0.0;
    r->cross_enabled=c->crossfeed.preset!=DSP_CROSS_OFF;
    if (dsp_cross_design(&r->cross_a,&r->cross_b,&c->crossfeed,e->rate)!=DSP_OK) r->cross_enabled=0;
}

static int runtime_set(dsp_engine *e, struct dsp_slot *s, const dsp_config *c) {
    int i;
    for (i=0;i<c->eq.count;++i) if (c->eq.filters[i].enabled && c->eq.filters[i].frequency>=e->rate*0.5) return DSP_ERROR;
    if (c->crossfeed.preset==DSP_CROSS_CUSTOM && c->crossfeed.cutoff_hz>=e->rate*0.5) return DSP_ERROR;
    runtime_init(e,s,c); return DSP_OK;
}

static void update_gain(dsp_engine *e, struct dsp_slot *s) {
    const dsp_config *c=&s->config;
    double g=dsp_db_to_linear(c->manual_preamp_db+(c->eq.enabled ? c->eq.preamp_db : 0));
    if (c->eq.auto_preamp) g*=dsp_db_to_linear(dsp_eq_auto_preamp(&c->eq,e->rate));
    g*=dsp_replaygain_gain(&c->replaygain,&e->tags);
    s->runtime.gain[0]=g*(c->balance>0 ? dsp_db_to_linear(-c->balance) : 1.0);
    s->runtime.gain[1]=g*(c->balance<0 ? dsp_db_to_linear(c->balance) : 1.0);
}

static void lock(dsp_engine *e) { while (__sync_lock_test_and_set(&e->control_lock,1)) {} }
static void unlock(dsp_engine *e) { __sync_lock_release(&e->control_lock); }

int dsp_config_equal(const dsp_config *a, const dsp_config *b) {
    int i;
    if (a->eq.enabled!=b->eq.enabled || a->eq.preamp_db!=b->eq.preamp_db || a->eq.auto_preamp!=b->eq.auto_preamp || a->eq.count!=b->eq.count) return 0;
    for (i=0;i<a->eq.count;++i) {
        const dsp_filter *x=&a->eq.filters[i], *y=&b->eq.filters[i];
        if (x->enabled!=y->enabled || x->type!=y->type || x->frequency!=y->frequency || x->gain_db!=y->gain_db || x->q!=y->q) return 0;
    }
    return a->crossfeed.preset==b->crossfeed.preset && a->crossfeed.cutoff_hz==b->crossfeed.cutoff_hz && a->crossfeed.feed_db==b->crossfeed.feed_db &&
        a->replaygain.mode==b->replaygain.mode && a->replaygain.prevent_clipping==b->replaygain.prevent_clipping && a->replaygain.fallback_db==b->replaygain.fallback_db &&
        a->manual_preamp_db==b->manual_preamp_db && a->balance==b->balance && a->limiter==b->limiter && a->bypass==b->bypass;
}

static int dsp_config_write_locked(dsp_engine *e, const dsp_config *c, int force) {
    int i, candidate=-1, active, previous, published;
    if (!e || !c || dsp_config_validate(c)!=DSP_OK) return DSP_ERROR;
    active=read_int(&e->active); previous=read_int(&e->previous); published=read_int(&e->published);
    if (!force && dsp_config_equal(&e->slots[published].config,c)) return DSP_OK;
    for (i=0;i<DSP_SLOTS;++i) if (i!=active && i!=previous && i!=published) { candidate=i; break; }
    if (candidate<0 || runtime_set(e,&e->slots[candidate],c)!=DSP_OK) return DSP_ERROR;
    update_gain(e,&e->slots[candidate]);
    write_int(&e->published,candidate);
    return DSP_OK;
}

int dsp_config_write(dsp_engine *e, const dsp_config *c) {
    int result;
    if (!e || !c || dsp_config_validate(c)!=DSP_OK) return DSP_ERROR;
    lock(e); result=dsp_config_write_locked(e,c,0); unlock(e); return result;
}

dsp_engine *dsp_create(unsigned int rate) {
    dsp_engine *e;
    dsp_config c;
    if (rate<1000 || rate>768000) return NULL;
    e=(dsp_engine *)calloc(1,sizeof(*e)); if (!e) return NULL;
    e->rate=rate; e->active=0; e->published=0; e->previous=-1; e->fade_len=rate*DSP_FADE_MS/1000;
    if (!e->fade_len) e->fade_len=1;
    dsp_config_init(&c); c.bypass=1; runtime_init(e,&e->slots[0],&c); update_gain(e,&e->slots[0]);
    return e;
}

void dsp_destroy(dsp_engine *e) { free(e); }

int dsp_set_sample_rate(dsp_engine *e, unsigned int rate) {
    dsp_config c; int r, i;
    if (!e || rate<1000 || rate>768000) return DSP_ERROR;
    lock(e);
    if (e->rate==rate) { unlock(e); return DSP_OK; }
    c=e->slots[read_int(&e->published)].config;
    for (i=0;i<c.eq.count;++i) if (c.eq.filters[i].enabled && c.eq.filters[i].frequency>=rate*0.5) { unlock(e); return DSP_ERROR; }
    if (c.crossfeed.preset==DSP_CROSS_CUSTOM && c.crossfeed.cutoff_hz>=rate*0.5) { unlock(e); return DSP_ERROR; }
    e->rate=rate; e->fade_len=rate*DSP_FADE_MS/1000;
    if (!e->fade_len) e->fade_len=1;
    r=dsp_config_write_locked(e,&c,1); unlock(e);
    return r;
}

int dsp_set_config(dsp_engine *e, const dsp_config *c) { return dsp_config_write(e,c); }

int dsp_get_config(const dsp_engine *e, dsp_config *c) {
    int p;
    if (!e || !c) return DSP_ERROR;
    lock((dsp_engine *)e);
    p=read_int(&e->published);
    *c=e->slots[p].config; unlock((dsp_engine *)e); return DSP_OK;
}

int dsp_set_bypass(dsp_engine *e, int bypass) {
    dsp_config c;
    if (!e || dsp_get_config(e,&c)!=DSP_OK) return DSP_ERROR;
    c.bypass=bypass!=0; return dsp_config_write(e,&c);
}

int dsp_set_direct_source(dsp_engine *e, int direct) { if (!e) return DSP_ERROR; write_int(&e->direct,direct!=0); return DSP_OK; }
int dsp_set_native_dsd(dsp_engine *e, int native_dsd) { if (!e) return DSP_ERROR; write_int(&e->native_dsd,native_dsd!=0); return DSP_OK; }

int dsp_set_replaygain_tags(dsp_engine *e, const dsp_replaygain_tags *tags) {
    dsp_config c; int result;
    if (!e) return DSP_ERROR;
    lock(e);
    if (tags) e->tags=*tags; else memset(&e->tags,0,sizeof(e->tags));
    c=e->slots[read_int(&e->published)].config;
    result=dsp_config_write_locked(e,&c,1);
    unlock(e);
    return result;
}

void dsp_reset(dsp_engine *e) {
    int i;
    if (!e) return;
    lock(e);
    for (i=0;i<DSP_SLOTS;++i) {
        memset(e->slots[i].runtime.state,0,sizeof(e->slots[i].runtime.state));
        memset(e->slots[i].runtime.cross,0,sizeof(e->slots[i].runtime.cross));
        e->slots[i].runtime.limiter_env=0.0;
    }
    e->fade_pos=0; e->anchor_l=e->anchor_r=0; write_int(&e->previous,-1);
    unlock(e);
}

static size_t format_size(dsp_format f) { switch(f) { case DSP_S16_LE:return 2; case DSP_S24_3LE:return 3; case DSP_S24_LE:case DSP_S32_LE:case DSP_FLOAT_LE:return 4; } return 0; }

static double read_sample(const unsigned char *p, dsp_format f) {
    switch (f) {
    case DSP_S16_LE: { int v=p[0]|((int)p[1]<<8); if (v&32768) v-=65536; return v/32768.0; }
    case DSP_S24_LE:
    case DSP_S24_3LE: { int32_t v=p[0]|((int32_t)p[1]<<8)|((int32_t)p[2]<<16); if (v&8388608) v-=16777216; return v/8388608.0; }
    case DSP_S32_LE: { uint32_t u=(uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); int32_t v; memcpy(&v,&u,4); return v/2147483648.0; }
    case DSP_FLOAT_LE: { uint32_t u=(uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); float v; memcpy(&v,&u,4); return v; }
    }
    return 0;
}

static void read_stereo(const unsigned char *p, dsp_format f, double *l, double *r) {
#ifdef __ARM_NEON
    if (f==DSP_S16_LE) {
        int16_t data[4]={0}; int16x4_t v;
        memcpy(data,p,4); v=vld1_s16(data);
        *l=vget_lane_s16(v,0)/32768.0; *r=vget_lane_s16(v,1)/32768.0; return;
    }
    if (f==DSP_S32_LE) {
        int32_t data[2]; int32x2_t v;
        memcpy(data,p,8); v=vld1_s32(data);
        *l=vget_lane_s32(v,0)/2147483648.0; *r=vget_lane_s32(v,1)/2147483648.0; return;
    }
#endif
    *l=read_sample(p,f); *r=read_sample(p+format_size(f),f);
}

static void write_sample(unsigned char *p, dsp_format f, double x) {
    int v; uint32_t u;
    if (f==DSP_FLOAT_LE) { float v32; if (x>1.0) x=1.0; if (x < -1.0) x=-1.0; v32=(float)x; memcpy(&u,&v32,4); }
    else if (f==DSP_S16_LE) { if (x>0.999969482421875) x=0.999969482421875; if (x < -1.0) x=-1.0; v=(int)floor(x*32768.0+0.5); if (v>32767) v=32767; p[0]=(unsigned char)v; p[1]=(unsigned char)(v>>8); return; }
    else if (f==DSP_S24_LE || f==DSP_S24_3LE) {
        if (x>8388607.0/8388608.0) x=8388607.0/8388608.0;
        if (x < -1.0) x=-1.0;
        u=(uint32_t)(int32_t)floor(x*8388608.0+0.5);
        if (f==DSP_S24_3LE) { p[0]=(unsigned char)u; p[1]=(unsigned char)(u>>8); p[2]=(unsigned char)(u>>16); return; }
    }
    else { if (x>0.9999999995343387) x=0.9999999995343387; if (x < -1.0) x=-1.0; if (x>=0.9999999995343387) v=2147483647; else v=(int)floor(x*2147483648.0+0.5); u=(uint32_t)v; }
    p[0]=(unsigned char)u; p[1]=(unsigned char)(u>>8); p[2]=(unsigned char)(u>>16); p[3]=(unsigned char)(u>>24);
}

static double clamp_sample(double x) {
    if (x>1.0) return 1.0;
    if (x < -1.0) return -1.0;
    return x;
}

static void wet(dsp_runtime *r, int count, double *l, double *rr) {
    int i;
    for (i=0;i<count;++i) dsp_biquad_process(&r->bands[i],&r->state[i][0],&r->state[i][1],l,rr);
    dsp_cross_process(r,l,rr);
    *l*=r->gain[0];
    *rr*=r->gain[1];
    if (r->limiter) {
        double al=fabs(*l), ar=fabs(*rr);
        double peak=al>ar ? al : ar;
        if (peak>r->limiter_env) r->limiter_env=peak;
        else r->limiter_env=peak+r->limiter_release*(r->limiter_env-peak);
        if (r->limiter_env>1.0) {
            *l/=r->limiter_env;
            *rr/=r->limiter_env;
        }
    }
    *l=clamp_sample(*l);
    *rr=clamp_sample(*rr);
}

static int slot_is_passthrough(const struct dsp_slot *s) {
    int i;
    const dsp_config *c=&s->config;
    const dsp_runtime *r=&s->runtime;
    if (c->bypass) return 1;
    if (r->cross_enabled || r->gain[0]!=1.0 || r->gain[1]!=1.0) return 0;
    if (c->eq.enabled) {
        for (i=0;i<c->eq.count;++i) {
            if (c->eq.filters[i].enabled) return 0;
        }
    }
    return 1;
}

int dsp_process(dsp_engine *e, dsp_format format, const void *input, void *output, size_t frames) {
    size_t i, size=format_size(format);
    const unsigned char *in=(const unsigned char *)input;
    unsigned char *out=(unsigned char *)output;
    int pub, active, previous;
    if (!e || !size || (!input && frames) || (!output && frames)) return DSP_ERROR;
    if (!frames) return DSP_OK;
    if (read_int(&e->direct) || read_int(&e->native_dsd)) { memmove(out,in,frames*2*size); return DSP_OK; }
    pub=read_int(&e->published); active=read_int(&e->active);
    if (pub!=active) {
        previous=active;
        if (read_int(&e->previous)>=0) { e->anchor_l=e->last_l-e->last_active_l; e->anchor_r=e->last_r-e->last_active_r; }
        else e->anchor_l=e->anchor_r=0;
        write_int(&e->previous,previous); write_int(&e->active,pub); e->fade_pos=0; active=pub;
    }
    previous=read_int(&e->previous);
    if (slot_is_passthrough(&e->slots[active]) &&
        (previous<0 || (e->anchor_l==0 && e->anchor_r==0 && slot_is_passthrough(&e->slots[previous])))) {
        /* There is nothing to fade, so preserve unused PCM container bits as well. */
        if (previous>=0) write_int(&e->previous,-1);
        memmove(out,in,frames*2*size);
        return DSP_OK;
    }
    for (i=0;i<frames;++i) {
        double l, rr, a,b;
        double oldl,oldr, x=1.0;
        read_stereo(in,format,&l,&rr); a=l; b=rr; oldl=l; oldr=rr;
        if (!e->slots[active].config.bypass) wet(&e->slots[active].runtime,e->slots[active].config.eq.count,&a,&b);
        e->last_active_l=a; e->last_active_r=b;
        if (previous>=0) {
            double pos=(double)e->fade_pos/e->fade_len;
            x=0.5-0.5*cos(DSP_PI*pos);
            if (!e->slots[previous].config.bypass) wet(&e->slots[previous].runtime,e->slots[previous].config.eq.count,&oldl,&oldr);
            oldl+=e->anchor_l*(1.0-x); oldr+=e->anchor_r*(1.0-x);
            l=oldl*(1.0-x)+a*x; rr=oldr*(1.0-x)+b*x;
            ++e->fade_pos;
            if (e->fade_pos>=e->fade_len) { l=a; rr=b; previous=-1; write_int(&e->previous,-1); }
        } else {
            l=a; rr=b;
        }
        e->last_l=l; e->last_r=rr;
        if (e->slots[active].config.bypass && previous<0) {
            memmove(out,in,2*size);
        } else {
            if (isnan(l)) l=0;
            if (isnan(rr)) rr=0;
            write_sample(out,format,l); write_sample(out+size,format,rr);
        }
        in+=2*size; out+=2*size;
    }
    return DSP_OK;
}

int dsp_process_interleaved(dsp_engine *e, dsp_format format, const void *input, void *output, size_t frames) { return dsp_process(e,format,input,output,frames); }
