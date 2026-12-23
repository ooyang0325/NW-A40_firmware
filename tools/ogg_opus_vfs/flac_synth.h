#ifndef FLAC_SYNTH_H
#define FLAC_SYNTH_H

#include <stddef.h>
#include <stdint.h>

#define FLAC_VFS_BLOCK_SIZE 4096u
#define FLAC_VFS_MAX_FRAME (FLAC_VFS_BLOCK_SIZE * 6u + 17u)
#define FLAC_VFS_MAX_SAMPLES ((UINT64_C(1) << 36) - 1)

uint8_t flac_vfs_crc8(const uint8_t *data, size_t length);
uint16_t flac_vfs_crc16(const uint8_t *data, size_t length);
size_t flac_vfs_frame_size(uint32_t frame_idx, uint32_t block_samples,
                           int channels, int sample_rate);
uint64_t flac_vfs_frame_offset(uint32_t frame_idx, int channels, int sample_rate);
uint64_t flac_vfs_total_audio_bytes(uint64_t total_samples, int channels, int sample_rate);
/* Returns 0 on success; offsets at or beyond EOF return -1. */
int flac_vfs_find_frame(uint64_t audio_offset, uint64_t total_samples, int channels,
                        int sample_rate, uint32_t *out_frame_idx, uint64_t *out_frame_off);
/* Returned header/picture buffers belong to the caller. Invalid pictures are omitted. */
uint8_t *flac_vfs_decode_picture(const char *text, size_t length, size_t *picture_len);
int flac_vfs_build_header(uint64_t total_samples, int channels, int sample_rate,
                          char *const *comments, const int *lengths, int count,
                          uint8_t **out, size_t *out_len);
size_t flac_vfs_encode_frame_24(uint32_t frame_idx, uint32_t block_samples,
                                int channels, int sample_rate, const float *pcm,
                                uint8_t *out, size_t capacity);

#endif
