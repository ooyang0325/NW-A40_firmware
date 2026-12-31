#include "dsp_internal.h"
#include "chain_telemetry.h"
#include <stdlib.h>
#if DSP_HAVE_NEON
#include <arm_neon.h>
#endif

#define DSP_SLOTS 4
#define DSP_BLOCK_FRAMES 64
#define DSP_NO_SLOT DSP_SLOTS
#define SLOT_STATE(pub, active, prev) ((pub) | ((active)<<2) | ((prev)<<4))
#define SLOT_PUBLISHED(state) ((state)&3)
#define SLOT_ACTIVE(state) (((state)>>2)&3)
#define SLOT_PREVIOUS(state) ((state)>>4)

struct dsp_slot {
    dsp_config config;
    dsp_runtime runtime;
    unsigned int rate;
    double eq_headroom_db;
};

struct dsp_engine {
    unsigned int rate;
    int slot_state, control_lock;
    int direct, native_dsd;
    double sony_eq10_db[DSP_SONY_EQ10_BANDS];
    struct dsp_slot slots[DSP_SLOTS];
    char preset[DSP_PRESET_NAME_MAX+1];
    dsp_replaygain_tags tags;
    unsigned int fade_pos, fade_len;
    double last_l, last_r, last_active_l, last_active_r, anchor_l, anchor_r;
};

static int read_int(const int *v) { return __sync_fetch_and_add((int *)v,0); }
static void write_int(int *v, int n) { __sync_lock_test_and_set(v,n); }

static int published_slot(const dsp_engine *e) { return SLOT_PUBLISHED(read_int(&e->slot_state)); }

static void release_previous(dsp_engine *e) {
    int state;
    do { state=read_int(&e->slot_state); }
    while (!__sync_bool_compare_and_swap(&e->slot_state,state,SLOT_STATE(SLOT_PUBLISHED(state),SLOT_ACTIVE(state),DSP_NO_SLOT)));
}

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
    c->usb_to_bt=1;
    c->ldac_24bit=1;
}

int dsp_config_validate(const dsp_config *c) {
    int i;
    if (!c || c->eq.count<0 || c->eq.count>DSP_MAX_BANDS || c->eq.preamp_db < -60 || c->eq.preamp_db>60 ||
        c->manual_preamp_db < -60 || c->manual_preamp_db>60 || c->balance < -12 || c->balance>12 ||
        c->replaygain.fallback_db < -60 || c->replaygain.fallback_db>60 || c->replaygain.mode<DSP_RG_OFF ||
        c->replaygain.mode>DSP_RG_ALBUM || c->tuning<DSP_TUNING_OFF || c->tuning>DSP_TUNING_DMPZ1 ||
        c->resampler<DSP_RESAMPLER_NEON || c->resampler>DSP_RESAMPLER_SOXR_VHQ ||
        c->resampler_phase<DSP_RESAMPLER_LINEAR || c->resampler_phase>DSP_RESAMPLER_MIN_PHASE ||
        (c->usb_to_bt!=0 && c->usb_to_bt!=1) ||
        (c->ldac_24bit!=0 && c->ldac_24bit!=1)) return DSP_ERROR;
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

static int filter_is_identity(const dsp_filter *f) {
    return (f->type==DSP_PEAK || f->type==DSP_LOW_SHELF || f->type==DSP_HIGH_SHELF) && f->gain_db==0.0;
}

static int append_filter(dsp_runtime *r, const dsp_filter *f, unsigned int rate) {
    dsp_biquad b;
    int index=r->active_count;
    if (dsp_biquad_design(&b,f,rate)!=DSP_OK) return 0;
#if DSP_HAVE_NEON
    /* Keep near-unit low-frequency poles on the existing double-precision path. */
    if (f->frequency<300.0) {
        index=r->double_count++;
        memmove(&r->bands[index+1],&r->bands[index],(r->active_count-index)*sizeof(b));
    }
#endif
    r->bands[index]=b;
    ++r->active_count;
    return 1;
}

static void runtime_init(dsp_engine *e, struct dsp_slot *s, const dsp_config *c) {
    static const double sony_freq[DSP_SONY_EQ10_BANDS]={31,62,125,250,500,1000,2000,4000,8000,16000};
    int i, tuning_count;
    const dsp_filter *tuning_bands=dsp_tuning_filters(c->tuning,&tuning_count);
    dsp_runtime *r=&s->runtime;
    memset(r,0,sizeof(*r)); s->config=*c;
    if (c->eq.enabled) {
        for (i=0;i<c->eq.count;++i) {
            if (!c->eq.filters[i].enabled || filter_is_identity(&c->eq.filters[i])) continue;
            append_filter(r,&c->eq.filters[i],e->rate);
        }
    }
    for (i=0;i<tuning_count;++i) {
        /* Sum section maxima for a conservative cascade bound, including DC/Nyquist. */
        if (append_filter(r,&tuning_bands[i],e->rate) && tuning_bands[i].gain_db>0)
            r->fixed_headroom_db+=tuning_bands[i].gain_db;
    }
    for (i=0;i<DSP_SONY_EQ10_BANDS;++i) {
        dsp_filter f={1,DSP_PEAK,sony_freq[i],e->sony_eq10_db[i],1.414};
        if (f.gain_db!=0 && append_filter(r,&f,e->rate) && f.gain_db>0)
            r->fixed_headroom_db+=f.gain_db;
    }
    s->rate=e->rate;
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
    if (c->eq.auto_preamp) g*=dsp_db_to_linear(s->eq_headroom_db-s->runtime.fixed_headroom_db);
    g*=dsp_replaygain_gain(&c->replaygain,&e->tags);
    s->runtime.gain[0]=g*(c->balance>0 ? dsp_db_to_linear(-c->balance) : 1.0);
    s->runtime.gain[1]=g*(c->balance<0 ? dsp_db_to_linear(c->balance) : 1.0);
}

static void lock(dsp_engine *e) { while (__sync_lock_test_and_set(&e->control_lock,1)) {} }
static void unlock(dsp_engine *e) { __sync_lock_release(&e->control_lock); }

static int eq_equal(const dsp_eq *a, const dsp_eq *b) {
    int i;
    if (a->enabled!=b->enabled || a->preamp_db!=b->preamp_db || a->auto_preamp!=b->auto_preamp || a->count!=b->count) return 0;
    for (i=0;i<a->count;++i) {
        const dsp_filter *x=&a->filters[i], *y=&b->filters[i];
        if (x->enabled!=y->enabled || x->type!=y->type || x->frequency!=y->frequency || x->gain_db!=y->gain_db || x->q!=y->q) return 0;
    }
    return 1;
}

int dsp_config_equal(const dsp_config *a, const dsp_config *b) {
    if (!eq_equal(&a->eq,&b->eq)) return 0;
    return a->crossfeed.preset==b->crossfeed.preset && a->crossfeed.cutoff_hz==b->crossfeed.cutoff_hz && a->crossfeed.feed_db==b->crossfeed.feed_db &&
        a->replaygain.mode==b->replaygain.mode && a->replaygain.prevent_clipping==b->replaygain.prevent_clipping && a->replaygain.fallback_db==b->replaygain.fallback_db &&
        a->manual_preamp_db==b->manual_preamp_db && a->balance==b->balance && a->limiter==b->limiter && a->bypass==b->bypass &&
        a->tuning==b->tuning && a->resampler==b->resampler && a->resampler_phase==b->resampler_phase &&
        a->usb_to_bt==b->usb_to_bt && a->ldac_24bit==b->ldac_24bit;
}

static int dsp_config_write_locked(dsp_engine *e, const dsp_config *c, int force) {
    int i, candidate=-1, state, published;
    const struct dsp_slot *old;
    if (!e || !c || dsp_config_validate(c)!=DSP_OK) return DSP_ERROR;
    state=read_int(&e->slot_state);
    published=SLOT_PUBLISHED(state);
    old=&e->slots[published];
    if (!force && dsp_config_equal(&old->config,c)) return DSP_OK;
    /* Audio may move these indices while we build, but cannot acquire the spare slot. */
    for (i=0;i<DSP_SLOTS;++i)
        if (i!=SLOT_ACTIVE(state) && i!=SLOT_PREVIOUS(state) && i!=published) { candidate=i; break; }
    if (candidate<0 || runtime_set(e,&e->slots[candidate],c)!=DSP_OK) return DSP_ERROR;
    e->slots[candidate].eq_headroom_db=old->rate==e->rate && eq_equal(&old->config.eq,&c->eq)
        ? old->eq_headroom_db : (c->eq.auto_preamp && c->eq.count ? dsp_eq_auto_preamp(&c->eq,e->rate) : 0);
    update_gain(e,&e->slots[candidate]);
    do { state=read_int(&e->slot_state); }
    while (!__sync_bool_compare_and_swap(&e->slot_state,state,SLOT_STATE(candidate,SLOT_ACTIVE(state),SLOT_PREVIOUS(state))));
    return DSP_OK;
}

int dsp_config_write(dsp_engine *e, const dsp_config *c) {
    int result;
    if (!e || !c || dsp_config_validate(c)!=DSP_OK) return DSP_ERROR;
    lock(e); result=dsp_config_write_locked(e,c,0); unlock(e); return result;
}

int dsp_config_write_preset(dsp_engine *e, const dsp_config *c, const char *preset) {
    int result;
    if (!e || !c || !preset || strlen(preset)>DSP_PRESET_NAME_MAX) return DSP_ERROR;
    lock(e);
    result=dsp_config_write_locked(e,c,0);
    if (result==DSP_OK) strcpy(e->preset,preset);
    unlock(e);
    return result;
}

int dsp_chain_config(dsp_engine *e, dsp_config *c, char *preset, double *gain) {
    const struct dsp_slot *s;
    if (!e) return DSP_ERROR;
    lock(e);
    s=&e->slots[published_slot(e)];
    *c=s->config;
    strcpy(preset,e->preset);
    *gain=s->runtime.gain[c->balance>0 ? 1 : 0];
    unlock(e);
    return DSP_OK;
}

dsp_engine *dsp_create(unsigned int rate) {
    dsp_engine *e;
    dsp_config c;
    if (rate<1000 || rate>768000) return NULL;
    e=(dsp_engine *)calloc(1,sizeof(*e)); if (!e) return NULL;
    e->rate=rate; e->slot_state=SLOT_STATE(0,0,DSP_NO_SLOT); e->fade_len=rate*DSP_FADE_MS/1000;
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
    c=e->slots[published_slot(e)].config;
    for (i=0;i<c.eq.count;++i) if (c.eq.filters[i].enabled && c.eq.filters[i].frequency>=rate*0.5) { unlock(e); return DSP_ERROR; }
    if (c.crossfeed.preset==DSP_CROSS_CUSTOM && c.crossfeed.cutoff_hz>=rate*0.5) { unlock(e); return DSP_ERROR; }
    e->rate=rate; e->fade_len=rate*DSP_FADE_MS/1000;
    if (!e->fade_len) e->fade_len=1;
    r=dsp_config_write_locked(e,&c,1); unlock(e);
    return r;
}

int dsp_set_config(dsp_engine *e, const dsp_config *c) { return dsp_config_write(e,c); }

int dsp_set_sony_eq10(dsp_engine *e, int enabled, const double gains_db[DSP_SONY_EQ10_BANDS]) {
    double gains[DSP_SONY_EQ10_BANDS]={0}, old[DSP_SONY_EQ10_BANDS];
    int i, result=DSP_OK;
    if (!e || (enabled && !gains_db)) return DSP_ERROR;
    if (enabled) for (i=0;i<DSP_SONY_EQ10_BANDS;++i) {
        double db=gains_db[i];
        if (!isfinite(db)) return DSP_ERROR;
        if (db!=0) gains[i]=db>10 ? 10 : db< -10 ? -10 : db;
    }
    lock(e);
    if (memcmp(e->sony_eq10_db,gains,sizeof(gains))!=0) {
        const dsp_config *c=&e->slots[published_slot(e)].config;
        memcpy(old,e->sony_eq10_db,sizeof(old));
        memcpy(e->sony_eq10_db,gains,sizeof(gains));
        result=dsp_config_write_locked(e,c,1);
        if (result!=DSP_OK) memcpy(e->sony_eq10_db,old,sizeof(old));
    }
    unlock(e);
    return result;
}

int dsp_pcm_is_active(dsp_engine *e) {
    dsp_config c;
    return dsp_get_config(e,&c)==DSP_OK && !c.bypass && !read_int(&e->direct) && !read_int(&e->native_dsd);
}

int dsp_get_config(const dsp_engine *e, dsp_config *c) {
    int p;
    if (!e || !c) return DSP_ERROR;
    lock((dsp_engine *)e);
    p=published_slot(e);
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
    c=e->slots[published_slot(e)].config;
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
#if DSP_HAVE_NEON
        memset(e->slots[i].runtime.state_f,0,sizeof(e->slots[i].runtime.state_f));
        e->slots[i].runtime.neon_state=0;
#endif
        memset(e->slots[i].runtime.cross,0,sizeof(e->slots[i].runtime.cross));
        e->slots[i].runtime.limiter_env=0.0;
    }
    e->fade_pos=0; e->anchor_l=e->anchor_r=0; release_previous(e);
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
    if (f==DSP_S16_LE) {
        int16_t raw[2];
        memcpy(raw,p,4);
        *l=raw[0]*(1.0/32768.0);
        *r=raw[1]*(1.0/32768.0);
        return;
    }
    if (f==DSP_S32_LE) {
        int32_t raw[2];
        memcpy(raw,p,8);
        *l=raw[0]*(1.0/2147483648.0);
        *r=raw[1]*(1.0/2147483648.0);
        return;
    }
    *l=read_sample(p,f); *r=read_sample(p+format_size(f),f);
}

static void write_sample(unsigned char *p, dsp_format f, double x) {
    int v; uint32_t u;
    if (f==DSP_FLOAT_LE) { float v32; if (x>1.0) x=1.0; if (x < -1.0) x=-1.0; v32=(float)x; memcpy(&u,&v32,4); }
    else if (f==DSP_S16_LE) {
        if (x>0.999969482421875) x=0.999969482421875;
        if (x < -1.0) x=-1.0;
        v=(int)(x*32768.0+32768.5)-32768;
        if (v>32767) v=32767;
        p[0]=(unsigned char)v; p[1]=(unsigned char)(v>>8); return;
    }
    else if (f==DSP_S24_LE || f==DSP_S24_3LE) {
        if (x>8388607.0/8388608.0) x=8388607.0/8388608.0;
        if (x < -1.0) x=-1.0;
        u=(uint32_t)((int32_t)(x*8388608.0+8388608.5)-8388608);
        if (f==DSP_S24_3LE) { p[0]=(unsigned char)u; p[1]=(unsigned char)(u>>8); p[2]=(unsigned char)(u>>16); return; }
    }
    else {
        if (x>=0.9999999995343387) u=UINT32_C(0x7fffffff);
        else if (x < -1.0) u=UINT32_C(0x80000000);
        /* The biased value fits uint32_t, so ARM converts it without a 64-bit libcall. */
        else u=(uint32_t)(x*2147483648.0+2147483648.5)^UINT32_C(0x80000000);
    }
    p[0]=(unsigned char)u; p[1]=(unsigned char)(u>>8); p[2]=(unsigned char)(u>>16); p[3]=(unsigned char)(u>>24);
}

static double clamp_sample(double x) {
    if (x>1.0) return 1.0;
    if (x < -1.0) return -1.0;
    return x;
}

static void biquad_step_d(const dsp_biquad *b, dsp_biquad_state *left, dsp_biquad_state *right, double *l, double *r) {
    double x=*l, y=*r;
    double yl=b->b0*x+left->d1;
    double yr=b->b0*y+right->d1;
    left->d1=b->b1*x-b->a1*yl+left->d2;
    right->d1=b->b1*y-b->a1*yr+right->d2;
    left->d2=b->b2*x-b->a2*yl;
    right->d2=b->b2*y-b->a2*yr;
    *l=yl; *r=yr;
}

/* Keep one band's state and coefficients in registers for a whole block. Cortex-A7 gains
   about 25-35%; out-of-order hosts may run slower, so benchmark changes on the device. */
static void biquad_block_d(const dsp_biquad *bq, dsp_biquad_state state[2], double (*x)[2], size_t frames) {
    const double b0=bq->b0, b1=bq->b1, b2=bq->b2, a1=bq->a1, a2=bq->a2;
    double l1=state[0].d1, l2=state[0].d2, r1=state[1].d1, r2=state[1].d2;
    size_t i;
    for (i=0;i<frames;++i) {
        double xl=x[i][0], xr=x[i][1];
        double yl=b0*xl+l1, yr=b0*xr+r1;
        l1=b1*xl-a1*yl+l2; r1=b1*xr-a1*yr+r2;
        l2=b2*xl-a2*yl; r2=b2*xr-a2*yr;
        x[i][0]=yl; x[i][1]=yr;
    }
    state[0].d1=l1; state[0].d2=l2; state[1].d1=r1; state[1].d2=r2;
}

#if DSP_HAVE_NEON
static void sync_filter_state(dsp_runtime *r, int neon) {
    int b, ch;
    if (r->neon_state==neon) return;
    for (b=r->double_count;b<r->active_count;++b) {
        for (ch=0;ch<2;++ch) {
            if (neon) {
                r->state_f[b].d1[ch]=(float)r->state[b][ch].d1;
                r->state_f[b].d2[ch]=(float)r->state[b][ch].d2;
            } else {
                r->state[b][ch].d1=r->state_f[b].d1[ch];
                r->state[b][ch].d2=r->state_f[b].d2[ch];
            }
        }
    }
    r->neon_state=neon;
}
#endif

static void wet(dsp_runtime *r, double *l, double *rr) {
    int i, count=r->active_count;
    for (i=0;i<count;++i) biquad_step_d(&r->bands[i],&r->state[i][0],&r->state[i][1],l,rr);
    if (r->cross_enabled) {
        double l0=*l, r0=*rr, ca=r->cross_a, cb=r->cross_b;
        double low_l=ca*r->cross[0].a+(1.0-ca)*l0;
        double low_r=ca*r->cross[1].a+(1.0-ca)*r0;
        r->cross[0].a=low_l; r->cross[1].a=low_r;
        *l=l0-cb*low_l+cb*low_r;
        *rr=r0-cb*low_r+cb*low_l;
    }
    *l*=r->gain[0];
    *rr*=r->gain[1];
    if (r->limiter) {
        double al=fabs(*l), ar=fabs(*rr);
        double peak=al>ar ? al : ar;
        if (peak>r->limiter_env) r->limiter_env=peak;
        else r->limiter_env=peak+r->limiter_release*(r->limiter_env-peak);
        if (r->limiter_env>1.0) {
            double inv=1.0/r->limiter_env;
            *l*=inv;
            *rr*=inv;
        }
    }
    *l=clamp_sample(*l);
    *rr=clamp_sample(*rr);
}

static int slot_is_passthrough(const struct dsp_slot *s) {
    const dsp_config *c=&s->config;
    const dsp_runtime *r=&s->runtime;
    if (c->bypass) return 1;
    if (r->cross_enabled || r->gain[0]!=1.0 || r->gain[1]!=1.0) return 0;
    return r->active_count==0;
}

#if DSP_HAVE_NEON
static void biquad_block_f32(const dsp_biquad *bq, dsp_biquad_state_f32 *st, float (*x)[2], size_t frames) {
    const float32x2_t b0=vdup_n_f32(bq->b0f), b1=vdup_n_f32(bq->b1f), b2=vdup_n_f32(bq->b2f);
    const float32x2_t a1=vdup_n_f32(bq->a1f), a2=vdup_n_f32(bq->a2f);
    float32x2_t d1=vld1_f32(st->d1), d2=vld1_f32(st->d2);
    size_t i;
    for (i=0;i<frames;++i) {
        float32x2_t v=vld1_f32(x[i]);
        float32x2_t y=vadd_f32(d1,vmul_f32(v,b0));
        d1=vmls_f32(vmla_f32(d2,v,b1),y,a1);
        d2=vmls_f32(vmul_f32(v,b2),y,a2);
        vst1_f32(x[i],y);
    }
    vst1_f32(st->d1,d1); vst1_f32(st->d2,d2);
}

static void process_steady_neon_s16(dsp_runtime *r, const unsigned char *in, unsigned char *out,
                                    size_t frames, double *last_l, double *last_r) {
    size_t i, done, n;
    int b;
    const int dcount=r->double_count;
    const int count=r->active_count;
    const int cross_enabled=r->cross_enabled;
    const int limiter_enabled=r->limiter;
    const float cross_a=(float)r->cross_a;
    const float cross_1ma=1.0f-cross_a;
    const float cross_b=(float)r->cross_b;
    const float lim_rel=(float)r->limiter_release;
    float lim_env=(float)r->limiter_env;
    float ca_arr[2];
    float block[DSP_BLOCK_FRAMES][2];
    float32x2_t vcross, vgain;
    const float32x2_t vmin=vdup_n_f32(-1.0f);
    const float32x2_t vmax=vdup_n_f32(32767.0f/32768.0f);
    const float32x2_t vbias=vdup_n_f32(32768.5f);
    const int32x2_t vsub=vdup_n_s32(32768);
    double ll=0.0, lr=0.0;

    sync_filter_state(r,1);
    ca_arr[0]=(float)r->cross[0].a;
    ca_arr[1]=(float)r->cross[1].a;
    vcross=vld1_f32(ca_arr);
    ca_arr[0]=(float)r->gain[0];
    ca_arr[1]=(float)r->gain[1];
    vgain=vld1_f32(ca_arr);

    for (done=0;done<frames;done+=n) {
        n=frames-done;
        if (n>DSP_BLOCK_FRAMES) n=DSP_BLOCK_FRAMES;
        if (dcount>0) {
            double wide[DSP_BLOCK_FRAMES][2];
            for (i=0;i<n;++i) read_stereo(in+4*i,DSP_S16_LE,&wide[i][0],&wide[i][1]);
            for (b=0;b<dcount;++b) biquad_block_d(&r->bands[b],r->state[b],wide,n);
            for (i=0;i<n;++i) { block[i][0]=(float)wide[i][0]; block[i][1]=(float)wide[i][1]; }
        } else {
            for (i=0;i<n;++i) {
                int16_t raw[2];
                memcpy(raw,in+4*i,4);
                block[i][0]=raw[0]*(1.0f/32768.0f);
                block[i][1]=raw[1]*(1.0f/32768.0f);
            }
        }
        in+=4*n;
        for (b=dcount;b<count;++b) biquad_block_f32(&r->bands[b],&r->state_f[b],block,n);
        for (i=0;i<n;++i) {
            int16_t raw[2];
            float32x2_t v=vld1_f32(block[i]);
            if (cross_enabled) {
                float32x2_t low=vmla_n_f32(vmul_n_f32(vcross,cross_a),v,cross_1ma);
                float32x2_t low_swapped=vrev64_f32(low);
                vcross=low;
                v=vmls_n_f32(vmla_n_f32(v,low_swapped,cross_b),low,cross_b);
            }
            v=vmul_f32(v,vgain);
            if (limiter_enabled) {
                float32x2_t av=vabs_f32(v);
                float32x2_t pk=vpmax_f32(av,av);
                float peak=vget_lane_f32(pk,0);
                if (peak>lim_env) lim_env=peak;
                else lim_env=peak+lim_rel*(lim_env-peak);
                if (lim_env>1.0f) v=vmul_n_f32(v,1.0f/lim_env);
            }
            v=vreinterpret_f32_u32(vand_u32(vreinterpret_u32_f32(v),vceq_f32(v,v)));
            v=vmax_f32(vmin,vmin_f32(vmax,v));
            ll=(double)vget_lane_f32(v,0);
            lr=(double)vget_lane_f32(v,1);
            {
                float32x2_t scaled=vadd_f32(vmul_n_f32(v,32768.0f),vbias);
                int32x2_t iv=vsub_s32(vcvt_s32_f32(scaled),vsub);
                raw[0]=(int16_t)vget_lane_s32(iv,0);
                raw[1]=(int16_t)vget_lane_s32(iv,1);
                memcpy(out,raw,4);
            }
            out+=4;
        }
    }
    if (cross_enabled) {
        vst1_f32(ca_arr,vcross);
        r->cross[0].a=ca_arr[0];
        r->cross[1].a=ca_arr[1];
    }
    r->limiter_env=lim_env;
    *last_l=ll; *last_r=lr;
}
#endif

static void process_steady_d(dsp_runtime *r, dsp_format format, const unsigned char *in,
                             unsigned char *out, size_t frames, double *last_l, double *last_r) {
    size_t i, done, n, size=format_size(format), step=2*size;
    int b;
    const int count=r->active_count;
    const int cross_enabled=r->cross_enabled;
    const int limiter_enabled=r->limiter;
    const double gain0=r->gain[0], gain1=r->gain[1];
    const double cross_a=r->cross_a, cross_1ma=1.0-cross_a, cross_b=r->cross_b;
    const double lim_rel=r->limiter_release;
    double ca0=r->cross[0].a, ca1=r->cross[1].a;
    double lim_env=r->limiter_env;
    double l=0.0, rr=0.0;
    double block[DSP_BLOCK_FRAMES][2];

    for (done=0;done<frames;done+=n) {
        n=frames-done;
        if (n>DSP_BLOCK_FRAMES) n=DSP_BLOCK_FRAMES;
        for (i=0;i<n;++i) read_stereo(in+i*step,format,&block[i][0],&block[i][1]);
        in+=n*step;
        for (b=0;b<count;++b) biquad_block_d(&r->bands[b],r->state[b],block,n);
        for (i=0;i<n;++i) {
            l=block[i][0]; rr=block[i][1];
            if (cross_enabled) {
                double low_l=ca0*cross_a+cross_1ma*l;
                double low_r=ca1*cross_a+cross_1ma*rr;
                ca0=low_l; ca1=low_r;
                l=l-cross_b*low_l+cross_b*low_r;
                rr=rr-cross_b*low_r+cross_b*low_l;
            }
            l*=gain0;
            rr*=gain1;
            if (limiter_enabled) {
                double al=fabs(l), ar=fabs(rr);
                double peak=al>ar ? al : ar;
                if (peak>lim_env) lim_env=peak;
                else lim_env=peak+lim_rel*(lim_env-peak);
                if (lim_env>1.0) {
                    double inv=1.0/lim_env;
                    l*=inv;
                    rr*=inv;
                }
            }
            if (isnan(l)) l=0.0;
            if (isnan(rr)) rr=0.0;
            l=clamp_sample(l);
            rr=clamp_sample(rr);
            write_sample(out,format,l);
            write_sample(out+size,format,rr);
            out+=step;
        }
    }
    r->cross[0].a=ca0; r->cross[1].a=ca1;
    r->limiter_env=lim_env;
    *last_l=l; *last_r=rr;
}

int dsp_process_with_path(dsp_engine *e, dsp_format format, const void *input, void *output,
                          size_t frames, dsp_chain_path *path) {
    size_t i=0, size=format_size(format);
    const unsigned char *in=(const unsigned char *)input;
    unsigned char *out=(unsigned char *)output;
    int pub, active, previous, state;
    if (!e || !size || (!input && frames) || (!output && frames)) return DSP_ERROR;
    if (!frames) return DSP_OK;
    pub=read_int(&e->native_dsd);
    if (pub || read_int(&e->direct)) {
        if (path) *path=pub ? DSP_CHAIN_DSD_PATH : DSP_CHAIN_PERFECT;
        memmove(out,in,frames*2*size);
        return DSP_OK;
    }
    do {
        state=read_int(&e->slot_state);
        pub=SLOT_PUBLISHED(state); active=SLOT_ACTIVE(state);
    } while (pub!=active && !__sync_bool_compare_and_swap(&e->slot_state,state,SLOT_STATE(pub,pub,active)));
    previous=SLOT_PREVIOUS(state);
    if (pub!=active) {
        if (previous!=DSP_NO_SLOT) { e->anchor_l=e->last_l-e->last_active_l; e->anchor_r=e->last_r-e->last_active_r; }
        else e->anchor_l=e->anchor_r=0;
        previous=active; e->fade_pos=0; active=pub;
    }
    if (slot_is_passthrough(&e->slots[active]) &&
        (previous==DSP_NO_SLOT || (e->anchor_l==0 && e->anchor_r==0 && slot_is_passthrough(&e->slots[previous])))) {
        /* There is nothing to fade, so preserve unused PCM container bits as well. */
        if (previous!=DSP_NO_SLOT) release_previous(e);
        if (path) *path=DSP_CHAIN_PERFECT;
        memmove(out,in,frames*2*size);
        return DSP_OK;
    }
    if (path) *path=DSP_CHAIN_DOUBLE;
#if DSP_HAVE_NEON
    if (previous!=DSP_NO_SLOT) {
        sync_filter_state(&e->slots[active].runtime,0);
        sync_filter_state(&e->slots[previous].runtime,0);
    }
#endif
    while (previous!=DSP_NO_SLOT && i<frames) {
        double l, rr, a, b, oldl, oldr;
        double pos=(double)e->fade_pos/e->fade_len;
        double x=0.5-0.5*cos(DSP_PI*pos);
        read_stereo(in,format,&l,&rr); a=l; b=rr; oldl=l; oldr=rr;
        if (!e->slots[active].config.bypass) wet(&e->slots[active].runtime,&a,&b);
        e->last_active_l=a; e->last_active_r=b;
        if (!e->slots[previous].config.bypass) wet(&e->slots[previous].runtime,&oldl,&oldr);
        oldl+=e->anchor_l*(1.0-x); oldr+=e->anchor_r*(1.0-x);
        l=oldl*(1.0-x)+a*x; rr=oldr*(1.0-x)+b*x;
        ++e->fade_pos;
        if (e->fade_pos>=e->fade_len) { l=a; rr=b; previous=DSP_NO_SLOT; release_previous(e); }
        e->last_l=l; e->last_r=rr;
        if (isnan(l)) l=0;
        if (isnan(rr)) rr=0;
        write_sample(out,format,l); write_sample(out+size,format,rr);
        in+=2*size; out+=2*size; ++i;
    }
    if (i<frames) {
        size_t rem=frames-i;
        if (slot_is_passthrough(&e->slots[active])) {
            if (path && i==0) *path=DSP_CHAIN_PERFECT;
            memmove(out,in,rem*2*size);
        } else {
#if DSP_HAVE_NEON
            if (format==DSP_S16_LE) {
                if (path) *path=DSP_CHAIN_NEON;
                process_steady_neon_s16(&e->slots[active].runtime,in,out,rem,&e->last_active_l,&e->last_active_r);
            } else
#endif
            {
#if DSP_HAVE_NEON
                sync_filter_state(&e->slots[active].runtime,0);
#endif
                process_steady_d(&e->slots[active].runtime,format,in,out,rem,&e->last_active_l,&e->last_active_r);
            }
            e->last_l=e->last_active_l;
            e->last_r=e->last_active_r;
        }
    }
    return DSP_OK;
}

int dsp_process(dsp_engine *e, dsp_format format, const void *input, void *output, size_t frames) {
    return dsp_process_with_path(e,format,input,output,frames,NULL);
}
