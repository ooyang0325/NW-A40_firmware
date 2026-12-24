#ifndef SRCONV_NEON_H
#define SRCONV_NEON_H

#include <stdint.h>

typedef int32_t (*srconv_io_fn)(const void *, void *, int32_t, int32_t);

/* ARM EABI layout shared by the two Sony DSOs. Pointers are native-sized in tests. */
struct srconv_state {
    int32_t input_rate, output_rate, up, down, channels;
    int32_t cutoff, half_length, taps, history;
    int32_t configured_frames, input_capacity, phase, input_units, max_frames, mode;
    int32_t allocated_bytes, has_handle, initialized;
    int32_t reserved[3];
    srconv_io_fn load, store;
    int32_t filter_design[2];
    float *coefficients;
    const float **forward;
    float *scratch;
    float *delay[2], *input[2], *output[2];
    int32_t neon;
    float *reversed_coefficients;
    const float **reverse;
    int32_t planar_copy;
};

int32_t SRConv_RateConvert(const void *input, void *output, int32_t frames,
                          int32_t *produced, struct srconv_state *state);
int32_t SRConvHr_RateConvert(const void *input, void *output, int32_t frames,
                             int32_t *produced, struct srconv_state *state);
void srconv_get_last_stats(int *in_rate, int *out_rate, long long *last_ms);
void srconv_get_chain_stats(int *in_rate, int *out_rate, long long *last_ms, int *settings);

#if defined(HAVE_LIBSOXR) && defined(DSP_TEST_SRCONV)
/* A negative mode restores the hook's configured selection. */
void srconv_set_test_mode(int mode, int phase);
#endif

#endif
