#include "flac_synth.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_METADATA 0xffffffu
#define MAX_PICTURE (4u * 1024u * 1024u)
#define FRAME_OVERHEAD 9u

static const uint32_t number_limits[] = {128, 2048, 65536, 2097152, 67108864};

static unsigned number_bytes(uint32_t n)
{
    unsigned i;
    for (i = 0; i < sizeof(number_limits) / sizeof(*number_limits); ++i)
        if (n < number_limits[i])
            break;
    return i + 1;
}

uint8_t flac_vfs_crc8(const uint8_t *data, size_t length)
{
    unsigned crc = 0;
    while (length--) {
        int bit;
        crc ^= *data++;
        for (bit = 0; bit < 8; ++bit)
            crc = ((crc << 1) ^ ((crc & 0x80) ? 0x07u : 0u)) & 0xffu;
    }
    return (uint8_t)crc;
}

uint16_t flac_vfs_crc16(const uint8_t *data, size_t length)
{
    unsigned crc = 0;
    while (length--) {
        int bit;
        crc ^= (unsigned)*data++ << 8;
        for (bit = 0; bit < 8; ++bit)
            crc = ((crc << 1) ^ ((crc & 0x8000) ? 0x8005u : 0u)) & 0xffffu;
    }
    return (uint16_t)crc;
}

size_t flac_vfs_frame_size(uint32_t frame_idx, uint32_t block_samples,
                           int channels, int sample_rate)
{
    (void)sample_rate;
    return FRAME_OVERHEAD + number_bytes(frame_idx) + (unsigned)channels *
           (1u + 3u * block_samples);
}

uint64_t flac_vfs_frame_offset(uint32_t frame_idx, int channels, int sample_rate)
{
    uint64_t offset = (uint64_t)frame_idx *
                      flac_vfs_frame_size(0, FLAC_VFS_BLOCK_SIZE, channels, sample_rate);
    unsigned i;
    for (i = 0; i < sizeof(number_limits) / sizeof(*number_limits); ++i)
        if (frame_idx > number_limits[i])
            offset += frame_idx - number_limits[i];
    return offset;
}

uint64_t flac_vfs_total_audio_bytes(uint64_t total_samples, int channels, int sample_rate)
{
    uint32_t n = (uint32_t)(total_samples / FLAC_VFS_BLOCK_SIZE);
    uint32_t tail = (uint32_t)(total_samples % FLAC_VFS_BLOCK_SIZE);
    return flac_vfs_frame_offset(n, channels, sample_rate) +
           (tail ? flac_vfs_frame_size(n, tail, channels, sample_rate) : 0);
}

int flac_vfs_find_frame(uint64_t offset, uint64_t total_samples, int channels,
                        int sample_rate, uint32_t *out_frame_idx, uint64_t *out_frame_off)
{
    uint32_t first = 0;
    uint64_t base = 0;
    unsigned i;
    if (offset >= flac_vfs_total_audio_bytes(total_samples, channels, sample_rate))
        return -1;
    for (i = 0; i < sizeof(number_limits) / sizeof(*number_limits); ++i) {
        uint64_t next = flac_vfs_frame_offset(number_limits[i], channels, sample_rate);
        if (offset < next)
            break;
        first = number_limits[i];
        base = next;
    }
    *out_frame_idx = first + (uint32_t)((offset - base) /
        flac_vfs_frame_size(first, FLAC_VFS_BLOCK_SIZE, channels, sample_rate));
    *out_frame_off = flac_vfs_frame_offset(*out_frame_idx, channels, sample_rate);
    return 0;
}

static void put_be(uint8_t *dst, uint64_t value, unsigned bytes)
{
    while (bytes) {
        dst[--bytes] = (uint8_t)value;
        value >>= 8;
    }
}

static void put_le32(uint8_t *dst, uint32_t value)
{
    unsigned i;
    for (i = 0; i < 4; ++i)
        dst[i] = (uint8_t)(value >> (8 * i));
}

static unsigned sample_rate_code(int rate)
{
    static const int rates[] = {0, 88200, 176400, 192000, 8000, 16000,
                                 22050, 24000, 32000, 44100, 48000, 96000};
    unsigned i;
    for (i = 1; i < sizeof(rates) / sizeof(*rates); ++i)
        if (rates[i] == rate)
            return i;
    return 0;
}

size_t flac_vfs_encode_frame_24(uint32_t frame_idx, uint32_t block_samples,
                                int channels, int sample_rate, const float *pcm,
                                uint8_t *out, size_t capacity)
{
    unsigned n = number_bytes(frame_idx), i;
    uint8_t *p = out;
    int ch;
    size_t size;
    if (!block_samples || block_samples > FLAC_VFS_BLOCK_SIZE ||
        (channels != 1 && channels != 2) || frame_idx > INT32_MAX)
        return 0;
    size = flac_vfs_frame_size(frame_idx, block_samples, channels, sample_rate);
    if (capacity < size)
        return 0;
    *p++ = 0xff;
    *p++ = 0xf8;
    *p++ = (uint8_t)(0x70u | sample_rate_code(sample_rate));
    *p++ = (uint8_t)(((channels - 1) << 4) | 0x0c);
    for (i = n - 1; i > 0; --i) {
        p[i] = (uint8_t)(0x80u | (frame_idx & 0x3fu));
        frame_idx >>= 6;
    }
    p[0] = (uint8_t)((n == 1 ? 0u : (0xffu << (8 - n))) | frame_idx);
    p += n;
    put_be(p, block_samples - 1, 2);
    p += 2;
    *p = flac_vfs_crc8(out, (size_t)(p - out));
    ++p;
    for (ch = 0; ch < channels; ++ch) {
        *p++ = 0x02;
        for (i = 0; i < block_samples; ++i) {
            float value = pcm[i * (unsigned)channels + (unsigned)ch];
            long q;
            if (isnan(value))
                q = 0;
            else if (value >= 1.0f)
                q = 8388607;
            else if (value <= -1.0f)
                q = -8388608;
            else {
                q = lrintf(value * 8388608.0f);
                if (q > 8388607)
                    q = 8388607;
            }
            put_be(p, (uint32_t)q, 3);
            p += 3;
        }
    }
    put_be(p, flac_vfs_crc16(out, (size_t)(p - out)), 2);
    return size;
}

static int digit(unsigned char ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

uint8_t *flac_vfs_decode_picture(const char *text, size_t length, size_t *picture_len)
{
    uint8_t *picture;
    size_t data_len = length, i, used = 0;
    unsigned value = 0, bits = 0;
    *picture_len = 0;
    if (!length || length % 4 || length > ((MAX_PICTURE + 2u) / 3u) * 4u)
        return NULL;
    while (data_len && text[data_len - 1] == '=')
        --data_len;
    if (length - data_len > 2 || data_len * 6u / 8u > MAX_PICTURE)
        return NULL;
    picture = malloc(data_len * 6u / 8u);
    if (!picture)
        return NULL;
    for (i = 0; i < data_len; ++i) {
        int d = digit((unsigned char)text[i]);
        if (d < 0) {
            free(picture);
            return NULL;
        }
        value = (value << 6) | (unsigned)d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            picture[used++] = (uint8_t)(value >> bits);
        }
    }
    if (value & ((1u << bits) - 1u)) {
        free(picture);
        return NULL;
    }
    *picture_len = used;
    return picture;
}

static int picture_tag(const char *comment, size_t len)
{
    static const char tag[] = "METADATA_BLOCK_PICTURE=";
    size_t i;
    if (len < sizeof(tag) - 1u)
        return 0;
    for (i = 0; i < sizeof(tag) - 1u; ++i) {
        char ch = comment[i];
        if (ch >= 'a' && ch <= 'z')
            ch = (char)(ch - 'a' + 'A');
        if (ch != tag[i])
            return 0;
    }
    return 1;
}

int flac_vfs_build_header(uint64_t samples, int channels, int rate,
                          char *const *comments, const int *lengths, int count,
                          uint8_t **out, size_t *out_len)
{
    static const char vendor[] = "NW-A40 Virtual FLAC";
    size_t comment_len = 8 + sizeof(vendor) - 1u, picture_len = 0;
    uint8_t *picture = NULL, *p;
    uint32_t frames, points, tags = 0, j;
    int i, seen_picture = 0;
    *out = NULL;
    *out_len = 0;
    if (samples > FLAC_VFS_MAX_SAMPLES || (channels != 1 && channels != 2) ||
        rate <= 0 || rate > 1048575 || count < 0)
        return -1;
    for (i = 0; i < count; ++i) {
        size_t len;
        if (lengths[i] < 0)
            goto fail;
        len = (size_t)lengths[i];
        if (picture_tag(comments[i], len)) {
            const size_t prefix = sizeof("METADATA_BLOCK_PICTURE=") - 1u;
            if (!seen_picture)
                picture = flac_vfs_decode_picture(comments[i] + prefix, len - prefix,
                                                  &picture_len);
            seen_picture = 1;
        } else {
            if (len + 4u > MAX_METADATA - comment_len)
                goto fail;
            comment_len += len + 4u;
            ++tags;
        }
    }
    frames = (uint32_t)((samples + FLAC_VFS_BLOCK_SIZE - 1u) / FLAC_VFS_BLOCK_SIZE);
    points = frames < 256u ? frames : 256u;
    *out_len = 42 + (4 + comment_len) + (picture ? 4 + picture_len : 0) + 4 + 18u * points;
    p = calloc(*out_len, 1);
    if (!p)
        goto fail;
    *out = p;
    memcpy(p, "fLaC", 4);
    p[7] = 34;
    put_be(p + 8, FLAC_VFS_BLOCK_SIZE, 2);
    put_be(p + 10, FLAC_VFS_BLOCK_SIZE, 2);
    put_be(p + 18, ((uint64_t)rate << 44) | ((uint64_t)(channels - 1) << 41) |
           (UINT64_C(23) << 36) | samples, 8);
    p += 42;
    put_be(p, (UINT32_C(4) << 24) | comment_len, 4);
    put_le32(p + 4, sizeof(vendor) - 1u);
    memcpy(p + 8, vendor, sizeof(vendor) - 1u);
    p += 8 + sizeof(vendor) - 1u;
    put_le32(p, tags);
    p += 4;
    for (i = 0; i < count; ++i) {
        size_t len = (size_t)lengths[i];
        if (!picture_tag(comments[i], len)) {
            put_le32(p, (uint32_t)len);
            memcpy(p + 4, comments[i], len);
            p += 4 + len;
        }
    }
    if (picture) {
        put_be(p, (UINT32_C(6) << 24) | picture_len, 4);
        memcpy(p + 4, picture, picture_len);
        p += 4 + picture_len;
    }
    free(picture);
    put_be(p, UINT32_C(0x83000000) | (18u * points), 4);
    p += 4;
    for (j = 0; j < points; ++j, p += 18) {
        uint32_t frame = points > 1 ? (uint32_t)((uint64_t)j * (frames - 1u) /
                                                 (points - 1u)) : 0;
        uint64_t sample = (uint64_t)frame * FLAC_VFS_BLOCK_SIZE;
        uint64_t remaining = samples - sample;
        put_be(p, sample, 8);
        put_be(p + 8, flac_vfs_frame_offset(frame, channels, rate), 8);
        put_be(p + 16, remaining < FLAC_VFS_BLOCK_SIZE ? remaining : FLAC_VFS_BLOCK_SIZE, 2);
    }
    return 0;
fail:
    free(picture);
    *out_len = 0;
    return -1;
}
