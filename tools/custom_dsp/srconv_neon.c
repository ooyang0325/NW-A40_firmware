#include "srconv_neon.h"
#include "chain_telemetry.h"
#ifndef DSP_TEST_SRCONV_STANDALONE
#include "dsp_internal.h"
#endif

#include <stddef.h>
#include <string.h>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize ("fp-contract=off")
#endif
#endif

#if !defined(__arm__) || !defined(__ARM_FEATURE_FMA)
#include <math.h>
#endif

#ifdef HAVE_LIBSOXR
#include <pthread.h>
#include <soxr.h>
#endif

static uint64_t last_rates;
static long long last_conversion_ms;
static int last_settings;
static const struct srconv_state *cur_stage_state, *other_stage_state;
static int32_t cur_stage_in, cur_stage_out, other_stage_in, other_stage_out;
static long long cur_stage_ms, other_stage_ms;

void srconv_get_chain_stats(int *in_rate, int *out_rate, long long *last_ms, int *settings)
{
    long long ms=__atomic_load_n(&last_conversion_ms,__ATOMIC_ACQUIRE);
    uint64_t rates=__atomic_load_n(&last_rates,__ATOMIC_RELAXED);
    if (in_rate) *in_rate=(int)(rates>>32);
    if (out_rate) *out_rate=(int)(uint32_t)rates;
    if (last_ms) *last_ms=ms;
    if (settings) *settings=__atomic_load_n(&last_settings,__ATOMIC_RELAXED);
}

void srconv_get_last_stats(int *in_rate, int *out_rate, long long *last_ms)
{
    srconv_get_chain_stats(in_rate,out_rate,last_ms,NULL);
}
#if defined(__arm__)
#define ABI_AT(field, offset) \
    typedef char srconv_abi_##field[(offsetof(struct srconv_state, field) == (offset)) ? 1 : -1]
ABI_AT(up, 0x08);
ABI_AT(down, 0x0c);
ABI_AT(channels, 0x10);
ABI_AT(half_length, 0x18);
ABI_AT(taps, 0x1c);
ABI_AT(history, 0x20);
ABI_AT(phase, 0x2c);
ABI_AT(input_units, 0x30);
ABI_AT(max_frames, 0x34);
ABI_AT(mode, 0x38);
ABI_AT(has_handle, 0x40);
ABI_AT(initialized, 0x44);
ABI_AT(load, 0x54);
ABI_AT(store, 0x58);
ABI_AT(forward, 0x68);
ABI_AT(scratch, 0x6c);
ABI_AT(delay, 0x70);
ABI_AT(input, 0x78);
ABI_AT(output, 0x80);
ABI_AT(neon, 0x88);
ABI_AT(reverse, 0x90);
ABI_AT(planar_copy, 0x94);
typedef char srconv_abi_size[(sizeof(struct srconv_state) == 0x98) ? 1 : -1];
#undef ABI_AT
#endif

static float scalar_fma(float acc, float sample, float coefficient)
{
#if defined(__arm__) && defined(__ARM_FEATURE_FMA)
    __asm__("vfma.f32 %0, %1, %2" : "+t"(acc) : "t"(sample), "t"(coefficient));
    return acc;
#else
    return fmaf(sample, coefficient, acc);
#endif
}

static float scalar_block(const float *x, const float *h)
{
    unsigned j;
    volatile float first = x[-1] * h[1];
    float acc = scalar_fma(first, x[0], h[0]);
    for (j = 2; j < 8; ++j)
        acc = scalar_fma(acc, x[-(ptrdiff_t)j], h[j]);
    return acc;
}

static float scalar_filter(const float *x, const float *h, int32_t taps,
                           const float *other_x, const float *other_h)
{
    int32_t i;
    float sum = 0.0f;
    if (!other_h)
        taps -= taps % 8;
    for (i = 0; i < taps; i += 8) {
        float block = scalar_block(x - i, h + i);
        unsigned j;
        if (other_h) {
            for (j = 0; j < 8; ++j)
                block = scalar_fma(block, other_x[i + j], other_h[i + j]);
        }
        sum += block;
    }
    return sum;
}

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
typedef float32x4_t srconv_vector;

static srconv_vector mac4(srconv_vector acc, const float *x, const float *h)
{
    srconv_vector samples = vld1q_f32(x), coefficients = vld1q_f32(h);
#if defined(__clang__) && defined(__arm__)
    /* Clang's intrinsic is a multiply-plus-add expression that may become VFMA. */
    __asm__("vmla.f32 %q0, %q1, %q2" : "+w"(acc) : "w"(samples), "w"(coefficients));
    return acc;
#else
    return vmlaq_f32(acc, samples, coefficients);
#endif
}
#else
typedef struct { float lane[4]; } srconv_vector;

/* ARMv7 Advanced SIMD uses default NaNs and flushes subnormals regardless of FPSCR. */
static float neon_value(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof bits);
    if ((bits & UINT32_C(0x7f800000)) == 0)
        bits &= UINT32_C(0x80000000);
    else if ((bits & UINT32_C(0x7fffffff)) > UINT32_C(0x7f800000))
        bits = UINT32_C(0x7fc00000);
    memcpy(&value, &bits, sizeof value);
    return value;
}

static srconv_vector mac4(srconv_vector acc, const float *x, const float *h)
{
    unsigned j;
    for (j = 0; j < 4; ++j) {
        volatile float product = neon_value(x[j]) * neon_value(h[j]);
        acc.lane[j] = neon_value(acc.lane[j] + neon_value(product));
    }
    return acc;
}
#endif

static float neon_filter(const float *x, const float *h, int32_t taps,
                         const float *other_x, const float *other_h)
{
    int32_t i;
    float lane[4];
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    srconv_vector acc = vdupq_n_f32(0.0f);
#else
    srconv_vector acc = {{0.0f, 0.0f, 0.0f, 0.0f}};
#endif

    /* Sony's rows and delay line are padded to eight taps. The two
       four-lane updates and the final reduction must keep their order. */
    for (i = 0; i < taps; i += 8) {
        if (other_h) {
            acc = mac4(acc, x - i - 7, h - i);
            acc = mac4(acc, x - i - 3, h - i + 4);
            acc = mac4(acc, other_x - i - 7, other_h - i);
            acc = mac4(acc, other_x - i - 3, other_h - i + 4);
        } else {
            acc = mac4(acc, x - i - 3, h - i + 4);
            acc = mac4(acc, x - i - 7, h - i);
        }
    }
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    vst1q_f32(lane, acc);
#else
    memcpy(lane, acc.lane, sizeof lane);
#endif
    return ((lane[1] + lane[0]) + lane[2]) + lane[3];
}

static int32_t rate_convert_legacy(const void *input, void *output, int32_t frames,
                                   int32_t *produced, struct srconv_state *s)
{
    int32_t ch, count, limit, consumed, old_phase, keep;
    int32_t up, down, split, stride, phase_step, mirror_origin;

    if (!s->has_handle)
        return -110;
    if (!s->initialized)
        return -111;
    if (frames > s->max_frames || frames <= 0)
        return -113;

    if (s->input_rate == s->output_rate) {
        count = s->load(input, s->planar_copy ? (void *)s->input : s->scratch,
                        s->channels, frames);
        *produced = s->store(s->planar_copy ? (const void *)s->input : s->scratch,
                             output, s->channels, count);
        return 0;
    }

    up = s->up;
    down = s->down;
    if (frames <= s->half_length / up && s->phase > frames * up)
        return -106;

    s->input_units = up * s->load(input, s->input, s->channels, frames);
    old_phase = s->phase;
    limit = s->input_units - old_phase - 1;
    count = limit / down;
    consumed = count * down;
    if (limit >= consumed) {
        ++count;
        consumed += down;
    }

    split = s->mode == 2;
    stride = down / up;
    phase_step = down % up;
    mirror_origin = split ? (2 * (up - 1)) % up + up : 0;
    keep = (2 * s->half_length) / up;
    for (ch = 0; ch < s->channels; ++ch) {
        const float *base = s->delay[ch] + s->history;
        int32_t index = old_phase / up, phase = old_phase % up;
        int32_t i;
        for (i = 0; i < count; ++i) {
            const float *x = base + index;
            const float *h, *other_h = NULL, *other_x = NULL;
            int32_t mirror = up - 1 - phase;
            int32_t other_phase = mirror_origin - phase;
            if (other_phase >= up)
                other_phase -= up;

            if (s->neon) {
                h = s->reverse[mirror] + ((s->taps / 8 - 1) * 8);
                if (split) {
                    /* The two mirrored halves walk back over adjacent delay windows. */
                    h = s->reverse[mirror] + (s->taps - 8) + (mirror != 0);
                    other_h = s->forward[other_phase] + (s->taps - 8);
                    other_x = x - s->taps;
                }
                s->output[ch][i] = neon_filter(x, h, s->taps, other_x, other_h);
            } else {
                h = s->forward[phase];
                if (split) {
                    h += mirror == 0;
                    other_h = s->forward[other_phase];
                    other_x = x + 1 - 2 * s->taps;
                }
                s->output[ch][i] = scalar_filter(x, h, s->taps, other_x, other_h);
            }

            index += stride;
            phase += phase_step;
            if (phase >= up) {
                phase -= up;
                ++index;
            }
        }
        memmove(s->delay[ch], s->delay[ch] + (s->history + frames - keep),
                (size_t)keep * sizeof(float));
    }
    s->phase = old_phase + consumed - s->input_units;
    *produced = s->store(s->output, output, s->channels, count);
    return 0;
}

#ifdef HAVE_LIBSOXR
enum { SOXR_SLOTS = 2 };

struct soxr_slot {
    soxr_t converter;
    const struct srconv_state *state;
    int32_t input_rate, output_rate, channels, max_frames, saved_phase, saved_units;
    int mode, phase, flushing;
    float *input[2], *output[2];
    srconv_io_fn load, store;
};

static pthread_mutex_t soxr_lock = PTHREAD_MUTEX_INITIALIZER;
static struct soxr_slot soxr_slots[SOXR_SLOTS]; /* Most recently used first. */

#ifdef DSP_TEST_SRCONV
static int test_mode = -1, test_phase;

void srconv_set_test_mode(int mode, int phase)
{
    pthread_mutex_lock(&soxr_lock);
    test_mode = mode;
    test_phase = phase;
    pthread_mutex_unlock(&soxr_lock);
}
#endif

static void discard_slot(struct soxr_slot *slot)
{
    soxr_delete(slot->converter);
    memset(slot, 0, sizeof(*slot));
}

static struct soxr_slot *find_slot(const struct srconv_state *s)
{
    size_t i;
    for (i = 0; i < SOXR_SLOTS; ++i)
        if (soxr_slots[i].state == s)
            return &soxr_slots[i];
    return NULL;
}

static int slot_matches(const struct soxr_slot *slot, const struct srconv_state *s,
                        int mode, int phase)
{
    int ch;
    if (slot->input_rate != s->input_rate || slot->output_rate != s->output_rate
        || slot->channels != s->channels || slot->max_frames != s->max_frames
        || slot->mode != mode || slot->phase != phase
        || slot->saved_phase != s->phase || slot->saved_units != s->input_units
        || slot->load != s->load || slot->store != s->store)
        return 0;
    for (ch = 0; ch < s->channels; ++ch)
        if (slot->input[ch] != s->input[ch] || slot->output[ch] != s->output[ch])
            return 0;
    return 1;
}

static struct soxr_slot *create_slot(const struct srconv_state *s, int mode, int phase)
{
    unsigned long recipe = mode == DSP_RESAMPLER_SOXR_VHQ ? SOXR_VHQ : SOXR_HQ;
    soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_S, SOXR_FLOAT32_S);
    soxr_runtime_spec_t runtime = soxr_runtime_spec(1);
    soxr_quality_spec_t quality = soxr_quality_spec(recipe |
        (phase == DSP_RESAMPLER_MIN_PHASE ? SOXR_MINIMUM_PHASE : SOXR_LINEAR_PHASE), 0);
    soxr_t converter = soxr_create(s->input_rate, s->output_rate, (unsigned)s->channels,
                                   NULL, &io, &quality, &runtime);
    struct soxr_slot *slot = !soxr_slots[0].state ? &soxr_slots[0] : &soxr_slots[1];
    int ch;

    if (!converter)
        return NULL;
    discard_slot(slot);
    slot->converter = converter;
    slot->state = s;
    slot->input_rate = s->input_rate;
    slot->output_rate = s->output_rate;
    slot->channels = s->channels;
    slot->max_frames = s->max_frames;
    slot->mode = mode;
    slot->phase = phase;
    slot->load = s->load;
    slot->store = s->store;
    for (ch = 0; ch < s->channels; ++ch) {
        slot->input[ch] = s->input[ch];
        slot->output[ch] = s->output[ch];
    }
    return slot;
}

/* Shadow the legacy delay line and rational clock without running its FIR. */
static void advance_legacy(struct srconv_state *s, int32_t frames, int32_t loaded)
{
    int ch;
    int64_t keep, units, phase;
    if (s->up <= 0 || s->down <= 0 || s->half_length < 0 || s->history < 0
        || s->phase < 0)
        return;
    keep = (2 * (int64_t)s->half_length) / s->up;
    units = (int64_t)s->up * loaded;
    if (keep > (int64_t)s->history + frames || (uint64_t)keep > SIZE_MAX / sizeof(float)
        || units > INT32_MAX)
        return;
    for (ch = 0; ch < s->channels; ++ch)
        if (s->delay[ch] && keep)
            memmove(s->delay[ch], s->delay[ch] + ((int64_t)s->history + frames - keep),
                    (size_t)keep * sizeof(float));
    phase = s->phase - units;
    if (phase < 0)
        phase = (phase % s->down + s->down) % s->down;
    s->input_units = (int32_t)units;
    s->phase = (int32_t)phase;
}

/* No caller capacity argument: cap regular blocks at their ceiling rate ratio,
   and size explicit flush blocks like a max_frames input block. */
static int try_soxr(const void *input, void *output, int32_t frames,
                    int32_t *produced, struct srconv_state *s, int *settings)
{
    struct soxr_slot *slot;
    int32_t loaded = 0;
    int mode = DSP_RESAMPLER_NEON, phase = DSP_RESAMPLER_LINEAR, ch;
    int handled = 0;
    int64_t limit;
    size_t done = 0, used = 0;
    const float *planes[2] = {NULL, NULL};

    pthread_mutex_lock(&soxr_lock);
#ifdef DSP_TEST_SRCONV
    if (test_mode >= 0) {
        mode = test_mode;
        phase = test_phase;
    } else
#endif
    {
#ifndef DSP_TEST_SRCONV_STANDALONE
        mode = dsp_hook_get_resampler_mode();
        phase = dsp_hook_get_resampler_phase();
#endif
    }
    slot = find_slot(s);
    if ((mode != DSP_RESAMPLER_SOXR_HQ && mode != DSP_RESAMPLER_SOXR_VHQ)
        || !s->has_handle || !s->initialized
        || s->max_frames <= 0 || s->input_rate <= 0 || s->output_rate <= 0
        || s->input_rate == s->output_rate || !s->load || !s->store
        || s->channels < 1 || s->channels > 2)
        goto fallback;
    if (frames < 0 || frames > s->max_frames || !output || !produced || (frames && !input))
        goto done;
    for (ch = 0; ch < s->channels; ++ch) {
        if (!s->input[ch] || !s->output[ch])
            goto fallback;
        planes[ch] = s->input[ch];
    }
    limit = ((int64_t)(frames ? frames : s->max_frames) * s->output_rate
             + s->input_rate - 1) / s->input_rate;
    if (limit > INT32_MAX || (uint64_t)limit > SIZE_MAX / sizeof(float))
        goto fallback;

    if (slot && (!slot_matches(slot, s, mode, phase) || (frames && slot->flushing))) {
        discard_slot(slot);
        slot = NULL;
    }
    if (!slot) {
        if (!frames) {
            *produced = 0;
            handled = 1;
            goto done;
        }
        slot = create_slot(s, mode, phase);
        if (!slot)
            goto done;
    }
    if (frames) {
        loaded = s->load(input, s->input, s->channels, frames);
        if (loaded < 0 || loaded > frames)
            goto fallback;
    } else {
        slot->flushing = 1;
    }
    if (soxr_process(slot->converter, frames ? planes : NULL, (size_t)loaded, &used,
                     s->output, (size_t)limit, &done)
        || used > (size_t)loaded || done > (size_t)limit)
        goto fallback;
    if (used < (size_t)loaded) {
        size_t extra = 0;
        for (ch = 0; ch < s->channels; ++ch)
            planes[ch] += used;
        /* libsoxr 0.1.3 buffers all supplied input when idone is NULL.
           Queue the remainder without exceeding this call's output capacity. */
        if (soxr_process(slot->converter, planes, (size_t)loaded - used, NULL,
                         s->output, 0, &extra) || extra != 0)
            goto fallback;
    }
    if (frames)
        advance_legacy(s, frames, loaded);
    slot->saved_phase = s->phase;
    slot->saved_units = s->input_units;
    if (!frames && done == 0)
        discard_slot(slot);
    else if (slot != soxr_slots) {
        struct soxr_slot recent = *slot;
        *slot = soxr_slots[0];
        soxr_slots[0] = recent;
    }
    if (done)
        s->store(s->output, output, s->channels, (int32_t)done);
    *produced = (int32_t)done;
    *settings=(phase<<8)|mode;
    handled = 1;
    goto done;

fallback:
    if (slot)
        discard_slot(slot);
done:
    pthread_mutex_unlock(&soxr_lock);
    return handled;
}
#endif

int32_t SRConv_RateConvert(const void *input, void *output, int32_t frames,
                          int32_t *produced, struct srconv_state *s)
{
    int32_t result;
    int settings=DSP_RESAMPLER_NEON;
#ifdef HAVE_LIBSOXR
    if (try_soxr(input, output, frames, produced, s,&settings))
        result=0;
    else
#endif
        result=rate_convert_legacy(input, output, frames, produced, s);
    if (result==0 && (frames>0 || *produced>0) && s->input_rate>0 && s->output_rate>0) {
        int32_t in_rate=s->input_rate, out_rate=s->output_rate;
        long long now=dsp_chain_now_ms();
        int chained, skip_pre=0;
        if (s!=cur_stage_state) {
            other_stage_state=cur_stage_state;
            other_stage_in=cur_stage_in;
            other_stage_out=cur_stage_out;
            other_stage_ms=cur_stage_ms;
            cur_stage_state=s;
        }
        cur_stage_in=s->input_rate;
        cur_stage_out=s->output_rate;
        cur_stage_ms=now;
        chained=other_stage_state && now>=other_stage_ms && now-other_stage_ms<200;
        if (chained) {
            /* SingleTrackResampler runs halved 8fs->4fs Pre-SRConv then 4fs->BT Main SRConv. */
            if (other_stage_in==192000 && other_stage_out==96000 &&
                in_rate==192000 && out_rate<192000)
                in_rate=384000;
            else if (other_stage_in==176400 && other_stage_out==88200 &&
                     in_rate==176400 && out_rate<176400)
                in_rate=352800;
            else if (((in_rate==192000 && out_rate==96000) ||
                      (in_rate==176400 && out_rate==88200)) &&
                     other_stage_in==in_rate && other_stage_out<out_rate)
                skip_pre=1;
        }
        if (!skip_pre) {
            uint64_t rates=((uint64_t)(uint32_t)in_rate<<32)|(uint32_t)out_rate;
            __atomic_store_n(&last_rates,rates,__ATOMIC_RELAXED);
            __atomic_store_n(&last_settings,settings,__ATOMIC_RELAXED);
            __atomic_store_n(&last_conversion_ms,now,__ATOMIC_RELEASE);
#if defined(__linux__) && !defined(DSP_TEST_SRCONV_STANDALONE)
            dsp_hook_publish_src(in_rate,out_rate,settings,now);
#endif
        }
    }
    return result;
}

int32_t SRConvHr_RateConvert(const void *input, void *output, int32_t frames,
                             int32_t *produced, struct srconv_state *s)
{
    return SRConv_RateConvert(input, output, frames, produced, s);
}
