#include "ogg_opus_decoder.h"
#include "flac_synth.h"

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>

#include <opus/opusfile.h>
#include <vorbis/vorbisfile.h>

typedef struct {
    OggOpusFile *opus;
    OggVorbis_File vorbis;
    int vorbis_open;
} decoder_state;

static FILE *(*libc_fopen)(const char *, const char *);
static size_t (*libc_fread)(void *, size_t, size_t, FILE *);
static int (*libc_fseek)(FILE *, off_t, int);
static off_t (*libc_ftell)(FILE *);
static int (*libc_fclose)(FILE *);
static int (*libc_ferror)(FILE *);
static pthread_once_t resolve_once = PTHREAD_ONCE_INIT;

static void resolve_io(void)
{
#define RESOLVE(ptr, symbol) do { \
    void *address = dlsym(RTLD_NEXT, symbol); \
    memcpy(&(ptr), &address, sizeof(ptr)); \
} while (0)
    RESOLVE(libc_fopen, "fopen");
    RESOLVE(libc_fread, "fread");
    RESOLVE(libc_fseek, "fseeko");
    RESOLVE(libc_ftell, "ftello");
    RESOLVE(libc_fclose, "fclose");
    RESOLVE(libc_ferror, "ferror");
#undef RESOLVE
}

static int seek_file(void *file, int64_t offset, int whence)
{
    off_t value = (off_t)offset;
    if ((int64_t)value != offset) {
        errno = EOVERFLOW;
        return -1;
    }
    return libc_fseek(file, value, whence);
}

static int opus_read(void *file, unsigned char *dst, int len)
{
    size_t n = libc_fread(dst, 1, (size_t)len, file);
    return !n && libc_ferror(file) ? -1 : (int)n;
}

static int opus_seek(void *file, opus_int64 offset, int whence)
{
    return seek_file(file, offset, whence);
}

static opus_int64 opus_tell(void *file)
{
    return libc_ftell(file);
}

static size_t vorbis_read(void *dst, size_t size, size_t count, void *file)
{
    return libc_fread(dst, size, count, file);
}

static int vorbis_seek(void *file, ogg_int64_t offset, int whence)
{
    return seek_file(file, offset, whence);
}

static long vorbis_tell(void *file)
{
    return libc_ftell(file);
}

static int close_file(void *file)
{
    return libc_fclose(file);
}

void ogg_opus_dec_close(ogg_opus_dec *dec)
{
    decoder_state *state = dec->state;
    free(dec->picture);
    if (state) {
        if (state->opus)
            op_free(state->opus);
        if (state->vorbis_open)
            ov_clear(&state->vorbis);
        free(state);
    }
    memset(dec, 0, sizeof(*dec));
}

int ogg_opus_dec_open(ogg_opus_dec *dec, const char *path)
{
    static const OpusFileCallbacks ocb = { opus_read, opus_seek, opus_tell, close_file };
    static const ov_callbacks vcb = { vorbis_read, vorbis_seek, close_file, vorbis_tell };
    static const char picture_key[] = "METADATA_BLOCK_PICTURE=";
    decoder_state *state;
    FILE *file;
    int64_t total;
    long bitrate;
    int i;
    memset(dec, 0, sizeof(*dec));
    pthread_once(&resolve_once, resolve_io);
    if (!libc_fopen || !libc_fread || !libc_fseek || !libc_ftell || !libc_fclose || !libc_ferror)
        return -1;
    state = calloc(1, sizeof(*state));
    if (!state)
        return -1;
    dec->state = state;
    file = libc_fopen(path, "rb");
    if (!file)
        goto fail;
    /* opusfile validates the OpusHead packet, regardless of filename suffix. */
    state->opus = op_open_callbacks(file, &ocb, NULL, 0, NULL);
    if (state->opus) {
        const OpusTags *tags = op_tags(state->opus, 0);
        total = op_pcm_total(state->opus, -1);
        bitrate = op_bitrate(state->opus, -1);
        dec->channels = 1;
        for (i = 0; i < op_link_count(state->opus); ++i)
            if (op_channel_count(state->opus, i) > 1)
                dec->channels = 2;
        dec->sample_rate = 48000;
        dec->codec = "Opus";
        if (tags) {
            dec->comments = tags->user_comments;
            dec->lengths = tags->comment_lengths;
            dec->count = tags->comments;
        }
    } else {
        vorbis_comment *tags;
        vorbis_info *info;
        if (libc_fseek(file, 0, SEEK_SET) || ov_open_callbacks(file, &state->vorbis, NULL, 0, vcb)) {
            libc_fclose(file);
            goto fail;
        }
        state->vorbis_open = 1;
        total = ov_pcm_total(&state->vorbis, -1);
        bitrate = ov_bitrate(&state->vorbis, -1);
        info = ov_info(&state->vorbis, 0);
        if (!info || info->rate <= 0 || info->rate > 1048575 || info->channels <= 0)
            goto fail;
        dec->sample_rate = (int)info->rate;
        dec->channels = 1;
        for (i = 0; i < ov_streams(&state->vorbis); ++i) {
            info = ov_info(&state->vorbis, i);
            if (!info || info->rate != dec->sample_rate || info->channels <= 0)
                goto fail;
            if (info->channels > 1)
                dec->channels = 2;
        }
        tags = ov_comment(&state->vorbis, 0);
        dec->codec = "Ogg Vorbis";
        if (tags) {
            dec->comments = tags->user_comments;
            dec->lengths = tags->comment_lengths;
            dec->count = tags->comments;
        }
    }
    if (total <= 0 || (uint64_t)total > FLAC_VFS_MAX_SAMPLES)
        goto fail;
    dec->total_samples = (uint64_t)total;
    dec->bitrate_kbps = bitrate > 0 ? bitrate / 1000 : 0;
    for (i = 0; i < dec->count; ++i) {
        const size_t key_len = sizeof(picture_key) - 1u;
        if (dec->lengths[i] >= (int)key_len &&
            !strncasecmp(dec->comments[i], picture_key, key_len)) {
            dec->picture = flac_vfs_decode_picture(dec->comments[i] + key_len,
                (size_t)dec->lengths[i] - key_len, &dec->picture_len);
            break;
        }
    }
    return 0;
fail:
    ogg_opus_dec_close(dec);
    return -1;
}

static void vorbis_mix(float **src, int channels, float *dst, int output, int frames)
{
    /* Vorbis order: FL, FC, FR, surrounds, LFE (except quad: FL, FR, SL, SR). */
    int i;
    for (i = 0; i < frames; ++i) {
        if (channels <= 2) {
            *dst++ = src[0][i];
            if (output == 2)
                *dst++ = src[channels - 1][i];
        } else {
            int j;
            float left = src[0][i], right = src[channels == 4 ? 1 : 2][i];
            float wl = 1.0f, wr = 1.0f;
            if (channels != 4) {
                left += 0.707107f * src[1][i];
                right += 0.707107f * src[1][i];
                wl += 0.707107f;
                wr += 0.707107f;
            }
            for (j = channels == 4 ? 2 : 3; j < channels; ++j) {
                if ((channels == 6 || channels == 7 || channels == 8) &&
                    (j == channels - 1 || (channels == 7 && j == 5))) {
                    left += 0.5f * src[j][i]; right += 0.5f * src[j][i];
                    wl += 0.5f; wr += 0.5f;
                } else if ((j - (channels == 4 ? 2 : 3)) % 2 == 0) {
                    left += 0.707107f * src[j][i]; wl += 0.707107f;
                } else {
                    right += 0.707107f * src[j][i]; wr += 0.707107f;
                }
            }
            *dst++ = left / wl;
            *dst++ = right / wr;
        }
    }
}

int ogg_opus_dec_read_frame(ogg_opus_dec *dec, uint32_t frame_idx, float *pcm,
                             uint32_t *nsamples)
{
    decoder_state *s = dec->state;
    uint64_t first = (uint64_t)frame_idx * FLAC_VFS_BLOCK_SIZE;
    int done = 0, target;
    *nsamples = 0;
    if (first >= dec->total_samples)
        return -1;
    if (frame_idx != dec->next_frame_idx &&
        (s->opus ? op_pcm_seek(s->opus, (opus_int64)first) :
                   ov_pcm_seek(&s->vorbis, (ogg_int64_t)first))) {
        dec->next_frame_idx = UINT32_MAX;
        return -1;
    }
    target = dec->total_samples - first < FLAC_VFS_BLOCK_SIZE ?
             (int)(dec->total_samples - first) : (int)FLAC_VFS_BLOCK_SIZE;
    while (done < target) {
        int n, left = target - done;
        float *out = pcm + done * dec->channels;
        if (s->opus) {
            n = dec->channels == 2 ? op_read_float_stereo(s->opus, out, left * 2) :
                                     op_read_float(s->opus, out, left, NULL);
        } else {
            float **planar;
            int link;
            n = (int)ov_read_float(&s->vorbis, &planar, left, &link);
            if (n > 0)
                vorbis_mix(planar, ov_info(&s->vorbis, link)->channels, out, dec->channels, n);
        }
        if (n <= 0) {
            dec->next_frame_idx = UINT32_MAX;
            return -1;
        }
        done += n;
    }
    *nsamples = (uint32_t)done;
    dec->next_frame_idx = frame_idx + 1;
    return 0;
}
