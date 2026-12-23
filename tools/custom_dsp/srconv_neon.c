#include "srconv_neon.h"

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

int32_t SRConv_RateConvert(const void *input, void *output, int32_t frames,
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
