#ifndef OGG_OPUS_DECODER_H
#define OGG_OPUS_DECODER_H

#include <stddef.h>
#include <stdint.h>

typedef struct ogg_opus_dec {
    int sample_rate;
    int channels;
    uint64_t total_samples;
    long bitrate_kbps;
    const char *codec;
    char **comments;
    int *lengths;
    int count;
    uint8_t *picture;
    size_t picture_len;
    uint32_t next_frame_idx;
    void *state;
} ogg_opus_dec;

int ogg_opus_dec_open(ogg_opus_dec *dec, const char *path);
int ogg_opus_dec_read_frame(ogg_opus_dec *dec, uint32_t frame_idx, float *pcm,
                             uint32_t *nsamples);
void ogg_opus_dec_close(ogg_opus_dec *dec);

#endif
