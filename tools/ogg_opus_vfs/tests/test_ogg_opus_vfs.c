#include "flac_synth.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICTURE "AAAAAwAAAAlpbWFnZS9wbmcAAAAAAAAAAQAAAAEAAAAYAAAAAAAAAAF4"
#define PICTURE_TAG "METADATA_BLOCK_PICTURE=" PICTURE
#define TRACK_TAG "TITLE=Virtual FLAC Test"

static uint64_t be(const uint8_t *p, unsigned bytes)
{
    uint64_t value = 0;
    while (bytes--)
        value = (value << 8) | *p++;
    return value;
}

static uint32_t le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t pcm24(const uint8_t *p)
{
    int32_t value = (int32_t)be(p, 3);
    return value & 0x800000 ? value - 0x1000000 : value;
}

static size_t check_header(const uint8_t *header, size_t len, uint64_t total, int channels, int rate)
{
    size_t pos = 4;
    unsigned blocks = 0;
    uint64_t frames = (total + FLAC_VFS_BLOCK_SIZE - 1) / FLAC_VFS_BLOCK_SIZE;
    unsigned points = frames > 256 ? 256 : (unsigned)frames;
    assert(len >= 42 && !memcmp(header, "fLaC", 4));
    while (pos + 4 <= len) {
        unsigned kind = header[pos] & 127u, last = header[pos] & 128u;
        size_t bytes = (size_t)be(header + pos + 1, 3);
        const uint8_t *p = header + pos + 4;
        assert(bytes <= len - pos - 4);
        switch (kind) {
        case 0: {
            uint64_t info = be(p + 10, 8);
            assert(blocks == 0 && bytes == 34 && !last);
            assert(be(p, 2) == 4096 && be(p + 2, 2) == 4096 && be(p + 4, 6) == 0);
            assert((info >> 44) == (unsigned)rate && ((info >> 41) & 7) == (unsigned)channels - 1);
            assert(((info >> 36) & 31) == 23 && (info & FLAC_VFS_MAX_SAMPLES) == total);
            assert(be(p + 18, 8) == 0 && be(p + 26, 8) == 0);
            break;
        }
        case 4: {
            uint32_t vendor, tags, i;
            size_t remain = bytes;
            int title = 0;
            assert(blocks == 1 && bytes >= 8 && !last);
            vendor = le(p);
            assert(vendor <= remain - 8);
            p += 4 + vendor;
            tags = le(p);
            p += 4;
            remain -= 8 + vendor;
            for (i = 0; i < tags; ++i) {
                uint32_t size;
                assert(remain >= 4);
                size = le(p);
                assert(size <= remain - 4);
                p += 4;
                if (size == sizeof(TRACK_TAG) - 1 && !memcmp(p, TRACK_TAG, size))
                    title = 1;
                assert(size < 23 || memcmp(p, "METADATA_BLOCK_PICTURE=", 23));
                p += size;
                remain -= 4 + size;
            }
            assert(title && remain == 0);
            break;
        }
        case 6:
            assert(blocks == 2 && bytes == 42 && !last);
            assert(be(p, 4) == 3 && be(p + 4, 4) == 9);
            assert(!memcmp(p + 8, "image/png", 9) && p[41] == 'x');
            break;
        case 3: {
            unsigned i;
            assert(blocks == 3 && bytes == points * 18 && last);
            for (i = 0; i < points; ++i, p += 18) {
                uint32_t index = points > 1 ? (uint32_t)(i * (frames - 1) / (points - 1)) : 0;
                uint64_t sample = (uint64_t)index * FLAC_VFS_BLOCK_SIZE;
                uint64_t remain = total - sample;
                assert(be(p, 8) == sample);
                assert(be(p + 8, 8) == flac_vfs_frame_offset(index, channels, rate));
                assert(be(p + 16, 2) == (remain < 4096 ? remain : 4096));
            }
            return pos + 4 + bytes;
        }
        default: assert(0);
        }
        pos += 4 + bytes;
        ++blocks;
    }
    assert(0 && "missing last SEEKTABLE metadata block");
    return 0;
}

static void synth_tests(void)
{
    static const uint8_t text[] = "123456789";
    static const float pcm[] = {-2, -1, -0.5f, 0, 0.5f, 1, 2, NAN};
    static const int32_t expected[] = {-8388608, -8388608, -4194304, 0, 4194304, 8388607, 8388607, 0};
    static const uint32_t indexes[] = {0, 127, 128, 2047, 2048, 65535, 65536, 2097151, 2097152};
    static const uint8_t coded[] = {0xe0, 0xa0, 0x80};
    char *comments[] = {TRACK_TAG, "album=Test album", PICTURE_TAG};
    int lengths[] = {(int)strlen(comments[0]), (int)strlen(comments[1]), (int)strlen(comments[2])};
    uint8_t *header, out[96], *picture;
    size_t len, size, i;
    const uint64_t total = (uint64_t)2049 * 4096 + 13;
    uint64_t running = 0, last;
    uint32_t k, index;

    assert(flac_vfs_crc8(text, sizeof(text) - 1) == 0xf4);
    assert(flac_vfs_crc16(text, sizeof(text) - 1) == 0xfee8);
    assert(!flac_vfs_decode_picture("AA=A", 4, &len) && len == 0);
    assert(!flac_vfs_decode_picture("Zh==", 4, &len) && len == 0);
    picture = flac_vfs_decode_picture("Zg==", 4, &len);
    assert(picture && len == 1 && picture[0] == 'f');
    free(picture);
    assert(!flac_vfs_build_header(total, 2, 44100, comments, lengths, 3, &header, &len));
    assert(check_header(header, len, total, 2, 44100) == len);
    free(header);

    assert(flac_vfs_frame_offset(127, 2, 48000) == UINT64_C(127) * 24588);
    assert(flac_vfs_frame_offset(128, 2, 48000) == UINT64_C(128) * 24588);
    assert(flac_vfs_frame_offset(2047, 2, 48000) == UINT64_C(128) * 24588 + 1919u * 24589);
    assert(flac_vfs_frame_offset(2048, 2, 48000) == UINT64_C(128) * 24588 + 1920u * 24589);
    for (k = 0; k < 2049; ++k)
        running += flac_vfs_frame_size(k, 4096, 2, 48000);
    assert(flac_vfs_frame_offset(k, 2, 48000) == running);
    assert(flac_vfs_total_audio_bytes(total, 2, 48000) == running + 92);
    assert(!flac_vfs_find_frame(running + 91, total, 2, 48000, &index, &last));
    assert(index == k && last == running);
    assert(flac_vfs_find_frame(running + 92, total, 2, 48000, &index, &last) == -1);
    for (i = 0; i < sizeof(indexes) / sizeof(*indexes); ++i) {
        uint64_t offset = flac_vfs_frame_offset(indexes[i], 1, 12345);
        uint64_t samples = (uint64_t)(indexes[i] + 1u) * 4096;
        assert(!flac_vfs_find_frame(offset, samples, 1, 12345, &index, &last));
        assert(index == indexes[i] && last == offset);
        if (offset) {
            assert(!flac_vfs_find_frame(offset - 1, samples, 1, 12345, &index, &last));
            assert(index == indexes[i] - 1);
            assert(offset - last == flac_vfs_frame_size(index, 4096, 1, 12345));
        }
    }
    size = flac_vfs_encode_frame_24(2048, 8, 1, 12345, pcm, out, sizeof(out));
    assert(size == 37 && out[0] == 0xff && out[1] == 0xf8 && out[2] == 0x70 && out[3] == 0x0c);
    assert(!memcmp(out + 4, coded, sizeof(coded)) && be(out + 7, 2) == 7);
    assert(out[9] == flac_vfs_crc8(out, 9) && out[10] == 2);
    assert(be(out + size - 2, 2) == flac_vfs_crc16(out, size - 2));
    for (i = 0; i < sizeof(expected) / sizeof(*expected); ++i)
        assert(pcm24(out + 11 + i * 3) == expected[i]);
    assert(!flac_vfs_encode_frame_24(2048, 8, 1, 12345, pcm, out, size - 1));
    assert(flac_vfs_encode_frame_24(127, 4, 2, 48000, pcm, out, sizeof(out)) == 36);
    assert(out[2] == 0x7a && out[3] == 0x1c && out[8] == 2 && out[21] == 2);
    assert(pcm24(out + 9) == expected[0] && pcm24(out + 22 + 3) == expected[3]);
    puts("FLAC synthesizer: PASS");
}

#ifdef VFS_INTEGRATION_TEST
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ogg/ogg.h>
#include <opus/opus.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vorbis/vorbisenc.h>

#define SAMPLES 10037
#define REPORT "/tmp/custom_dsp_vfs_codec.json"
#define OPUS_PACKET 960

static float sine(unsigned sample, int rate)
{
    return 0.45f * sinf(6.28318530718f * 440.0f * sample / (float)rate);
}

static void flush_pages(FILE *fp, ogg_stream_state *stream, int force)
{
    ogg_page page;
    while ((force ? ogg_stream_flush(stream, &page) : ogg_stream_pageout(stream, &page)) > 0) {
        assert(fwrite(page.header, 1, (size_t)page.header_len, fp) == (size_t)page.header_len);
        assert(fwrite(page.body, 1, (size_t)page.body_len, fp) == (size_t)page.body_len);
    }
}

static size_t put_comment(uint8_t *p, const char *text)
{
    uint32_t len = (uint32_t)strlen(text);
    p[0] = (uint8_t)len;
    p[1] = (uint8_t)(len >> 8);
    p[2] = (uint8_t)(len >> 16);
    p[3] = (uint8_t)(len >> 24);
    memcpy(p + 4, text, len);
    return 4 + len;
}

static void write_opus(const char *path)
{
    uint8_t head[] = {'O','p','u','s','H','e','a','d',1,2,0,0,0x80,0xbb,0,0,0,0,0};
    uint8_t tags[256] = "OpusTags", data[4000];
    ogg_stream_state stream;
    ogg_packet packet = {0};
    int err, skip, position;
    OpusEncoder *encoder = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &err);
    FILE *fp = fopen(path, "wb");
    size_t pos = 8;
    assert(fp && encoder && err == OPUS_OK && !ogg_stream_init(&stream, 101));
    assert(opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&skip)) == OPUS_OK);
    assert(opus_encoder_ctl(encoder, OPUS_SET_BITRATE(128000)) == OPUS_OK);
    head[10] = (uint8_t)skip;
    head[11] = (uint8_t)(skip >> 8);
    packet.packet = head;
    packet.bytes = sizeof(head);
    packet.b_o_s = 1;
    assert(!ogg_stream_packetin(&stream, &packet));
    flush_pages(fp, &stream, 1);
    pos += put_comment(tags + pos, "VFS");
    tags[pos] = 2;
    pos += 4;
    pos += put_comment(tags + pos, TRACK_TAG);
    pos += put_comment(tags + pos, PICTURE_TAG);
    packet.packet = tags;
    packet.bytes = (long)pos;
    packet.b_o_s = 0;
    packet.packetno = 1;
    assert(!ogg_stream_packetin(&stream, &packet));
    flush_pages(fp, &stream, 1);
    for (position = 0; position < SAMPLES + skip; position += OPUS_PACKET) {
        float samples[OPUS_PACKET * 2];
        int i, end = position + OPUS_PACKET;
        for (i = 0; i < OPUS_PACKET; ++i) {
            float value = position + i < SAMPLES ? sine((unsigned)(position + i), 48000) : 0;
            samples[2 * i] = value;
            samples[2 * i + 1] = value;
        }
        packet.bytes = opus_encode_float(encoder, samples, OPUS_PACKET, data, sizeof(data));
        assert(packet.bytes > 0);
        packet.packet = data;
        packet.e_o_s = end >= SAMPLES + skip;
        packet.granulepos = packet.e_o_s ? SAMPLES + skip : end;
        ++packet.packetno;
        assert(!ogg_stream_packetin(&stream, &packet));
        flush_pages(fp, &stream, (int)packet.e_o_s);
    }
    ogg_stream_clear(&stream);
    opus_encoder_destroy(encoder);
    assert(!fclose(fp));
}

static void write_vorbis(const char *path)
{
    vorbis_info info;
    vorbis_comment comments;
    vorbis_dsp_state dsp;
    vorbis_block block;
    ogg_stream_state stream;
    ogg_packet ident, tags, setup, packet;
    int offset = 0;
    FILE *fp = fopen(path, "wb");
    assert(fp);
    vorbis_info_init(&info);
    assert(!vorbis_encode_init_vbr(&info, 1, 44100, 0.4f));
    vorbis_comment_init(&comments);
    vorbis_comment_add(&comments, TRACK_TAG);
    vorbis_comment_add(&comments, PICTURE_TAG);
    assert(!vorbis_analysis_init(&dsp, &info) && !vorbis_block_init(&dsp, &block));
    assert(!ogg_stream_init(&stream, 102));
    assert(!vorbis_analysis_headerout(&dsp, &comments, &ident, &tags, &setup));
    assert(!ogg_stream_packetin(&stream, &ident) && !ogg_stream_packetin(&stream, &tags));
    assert(!ogg_stream_packetin(&stream, &setup));
    flush_pages(fp, &stream, 1);
    do {
        int count = SAMPLES - offset, i;
        if (count > 1024) count = 1024;
        if (count) {
            float **buffer = vorbis_analysis_buffer(&dsp, count);
            for (i = 0; i < count; ++i)
                buffer[0][i] = sine((unsigned)(offset + i), 44100);
            offset += count;
        }
        assert(!vorbis_analysis_wrote(&dsp, count));
        while (vorbis_analysis_blockout(&dsp, &block) == 1) {
            assert(!vorbis_analysis(&block, NULL));
            assert(!vorbis_bitrate_addblock(&block));
            while (vorbis_bitrate_flushpacket(&dsp, &packet)) {
                assert(!ogg_stream_packetin(&stream, &packet));
                flush_pages(fp, &stream, 0);
            }
        }
        if (!count) break;
    } while (1);
    flush_pages(fp, &stream, 1);
    ogg_stream_clear(&stream);
    vorbis_block_clear(&block);
    vorbis_dsp_clear(&dsp);
    vorbis_comment_clear(&comments);
    vorbis_info_clear(&info);
    assert(!fclose(fp));
}

static int legacy_stat64(const char *path, struct stat64 *st)
{
    int (*call)(const char *, struct stat64 *);
    void *symbol = dlsym(RTLD_DEFAULT, "stat64");
    assert(symbol);
    memcpy(&call, &symbol, sizeof(call));
    return call(path, st);
}

static int legacy_fstat64(int fd, struct stat64 *st)
{
    int (*call)(int, struct stat64 *);
    void *symbol = dlsym(RTLD_DEFAULT, "fstat64");
    assert(symbol);
    memcpy(&call, &symbol, sizeof(call));
    return call(fd, st);
}

static void check_report(const char *codec, int active)
{
    char json[192];
    FILE *fp = fopen(REPORT, "rb");
    size_t n;
    assert(fp);
    n = fread(json, 1, sizeof(json) - 1, fp);
    json[n] = '\0';
    assert(!fclose(fp));
    assert(strstr(json, codec) && strstr(json, "\"bits\":24"));
    assert(strstr(json, active ? "\"active\":true" : "\"active\":false"));
}

static void check_audio(const uint8_t *audio, uint64_t size, int channels, int rate)
{
    uint32_t frame;
    unsigned sample = 0;
    double error = 0;
    for (frame = 0; sample < SAMPLES; ++frame) {
        unsigned count = SAMPLES - sample, i;
        int ch;
        size_t len;
        const uint8_t *p = audio + flac_vfs_frame_offset(frame, channels, rate);
        if (count > 4096) count = 4096;
        len = flac_vfs_frame_size(frame, count, channels, rate);
        assert(p[0] == 0xff && p[1] == 0xf8 && p[4] == frame && be(p + 5, 2) == count - 1);
        assert(p[7] == flac_vfs_crc8(p, 7) && be(p + len - 2, 2) == flac_vfs_crc16(p, len - 2));
        for (ch = 0; ch < channels; ++ch) {
            const uint8_t *sub = p + 8 + ch * (1 + 3 * count);
            assert(*sub++ == 2);
            for (i = 0; i < count; ++i) {
                double decoded = pcm24(sub + 3 * i) / 8388608.0;
                double delta = decoded - sine(sample + i, rate);
                error += delta * delta;
            }
        }
        sample += count;
    }
    assert(size == flac_vfs_total_audio_bytes(SAMPLES, channels, rate));
    assert(sqrt(error / (SAMPLES * channels)) < 0.055);
}

static void exercise(const char *name, const char *codec, int channels, int rate)
{
    char magic[4];
    struct stat64 st, again;
    uint8_t *data;
    size_t header, bytes;
    off64_t middle;
    int fd;
    FILE *fp;
    assert(!legacy_stat64(name, &st) && S_ISREG(st.st_mode) && st.st_size > 0);
    assert(!legacy_stat64(name, &again) && st.st_size == again.st_size);
    assert(!access(name, R_OK) && access(name, W_OK) == -1 && errno == EACCES);
    bytes = (size_t)st.st_size;
    data = malloc(bytes);
    assert(data);
    fd = open64(name, O_RDONLY);
    assert(fd >= 0 && !legacy_fstat64(fd, &again) && again.st_size == st.st_size);
    assert(read(fd, magic, 4) == 4 && !memcmp(magic, "fLaC", 4));
    assert(lseek64(fd, 0, SEEK_END) == st.st_size);
    assert(lseek64(fd, 0, SEEK_SET) == 0 && read(fd, data, 42) == 42);
    assert(pread64(fd, data, bytes, 0) == (ssize_t)bytes);
    assert(lseek64(fd, 0, SEEK_CUR) == 42);
    header = check_header(data, bytes, SAMPLES, channels, rate);
    assert(bytes == header + flac_vfs_total_audio_bytes(SAMPLES, channels, rate));
    middle = (off64_t)(header + flac_vfs_frame_offset(1, channels, rate));
    assert(lseek64(fd, middle, SEEK_SET) == middle && read(fd, magic, 4) == 4);
    assert(!memcmp(magic, data + middle, 4));
    assert(lseek64(fd, 0, SEEK_SET) == 0 && read(fd, magic, 4) == 4 && !memcmp(magic, "fLaC", 4));
    check_report(codec, 1);
    assert(!close(fd));
    check_report(codec, 0);
    check_audio(data + header, bytes - header, channels, rate);
    fp = fopen(name, "rb");
    assert(fp && fileno(fp) >= 0 && !legacy_fstat64(fileno(fp), &again) && again.st_size == st.st_size);
    assert(fread(magic, 2, 2, fp) == 2 && !memcmp(magic, "fLaC", 4) && ftello(fp) == 4);
    assert(!fseeko(fp, (off_t)middle, SEEK_SET) && ftello(fp) == (off_t)middle);
    assert(fread(magic, 1, 4, fp) == 4 && !memcmp(magic, data + middle, 4));
    assert(!fseeko64(fp, 0, SEEK_END) && !fread(magic, 1, 4, fp) && feof(fp) && !ferror(fp));
    rewind(fp);
    assert(!feof(fp) && ftello(fp) == 0 && !fclose(fp));
    free(data);
}

typedef struct {
    int fd;
    uint8_t *data;
    size_t bytes, header, buffered;
} buffered_track;

static void prebuffer(buffered_track *track, const char *name, int channels, int rate)
{
    struct stat64 st;
    uint64_t audio = flac_vfs_total_audio_bytes(SAMPLES, channels, rate);
    track->fd = open64(name, O_RDONLY);
    assert(track->fd >= 0);
    assert(!legacy_stat64(name, &st) && st.st_size > 0 && (uint64_t)st.st_size > audio);
    track->bytes = (size_t)st.st_size;
    track->header = track->bytes - (size_t)audio;
    track->buffered = track->header + (size_t)flac_vfs_frame_offset(1, channels, rate);
    track->data = malloc(track->bytes);
    assert(track->data);
    assert(read(track->fd, track->data, track->buffered) == (ssize_t)track->buffered);
    assert(check_header(track->data, track->buffered, SAMPLES, channels, rate) == track->header);
}

static void *prebuffer_vorbis(void *arg)
{
    prebuffer(arg, "test.ogg.flac", 1, 44100);
    check_report("Ogg Vorbis", 1);
    return NULL;
}

static void gapless_handover(void)
{
    buffered_track opus, vorbis;
    pthread_t gap_player;
    size_t frame = flac_vfs_frame_size(1, FLAC_VFS_BLOCK_SIZE, 2, 48000);
    size_t remaining;
    uint8_t byte;

    prebuffer(&opus, "test.opus.flac", 2, 48000);
    check_report("Opus", 1);
    assert(!pthread_create(&gap_player, NULL, prebuffer_vorbis, &vorbis));
    assert(!pthread_join(gap_player, NULL));

    assert(read(opus.fd, opus.data + opus.buffered, frame) == (ssize_t)frame);
    check_report("Opus", 1);
    assert(!close(opus.fd));
    check_report("Ogg Vorbis", 1);
    free(opus.data);

    remaining = vorbis.bytes - vorbis.buffered;
    assert(read(vorbis.fd, vorbis.data + vorbis.buffered, remaining) == (ssize_t)remaining);
    assert(read(vorbis.fd, &byte, 1) == 0);
    check_audio(vorbis.data + vorbis.header, vorbis.bytes - vorbis.header, 1, 44100);
    assert(!close(vorbis.fd));
    check_report("Ogg Vorbis", 0);
    free(vorbis.data);
}

static void enumerate(int expected)
{
    int opus = 0, vorbis = 0;
    DIR *dir = opendir(".");
    struct dirent64 entry, *item;
    int (*next)(DIR *, struct dirent64 *, struct dirent64 **);
    void *symbol = dlsym(RTLD_DEFAULT, "readdir64_r");
    assert(dir && symbol);
    memcpy(&next, &symbol, sizeof(next));
    while (!next(dir, &entry, &item) && item) {
        if (!strcmp(item->d_name, expected ? "test.opus.flac" : "test.opus")) opus = 1;
        if (!strcmp(item->d_name, expected ? "test.ogg.flac" : "test.ogg")) vorbis = 1;
    }
    assert(!closedir(dir) && opus && vorbis);
}

static void integration(void)
{
    const char *config = getenv("CUSTOM_DSP_CONFIG");
    struct stat64 st;
    FILE *fp;
    assert(config);
    fp = fopen(config, "wb");
    assert(fp && fputs("[DSP]\nopus_ogg=1\n", fp) >= 0 && !fclose(fp));
    write_opus("test.opus");
    write_vorbis("test.ogg");
    write_opus("opus-in-ogg.ogg");
    enumerate(1);
    exercise("test.opus.flac", "Opus", 2, 48000);
    exercise("test.ogg.flac", "Ogg Vorbis", 1, 44100);
    exercise("opus-in-ogg.ogg.flac", "Opus", 2, 48000);
    gapless_handover();
    fp = fopen("test.opus.flac", "wb");
    assert(fp && fputs("literal", fp) >= 0 && !fclose(fp));
    assert(!legacy_stat64("test.opus.flac", &st) && st.st_size == 7);
    assert(!unlink("test.opus.flac"));
    fp = fopen(config, "wb");
    assert(fp && fputs("[DSP]\nopus_ogg=0 # disabled\n", fp) >= 0 && !fclose(fp));
    enumerate(0);
    assert(legacy_stat64("test.opus.flac", &st) == -1 && errno == ENOENT);
    assert(open64("test.ogg.flac", O_RDONLY) == -1 && errno == ENOENT);
    assert(!fopen("test.ogg.flac", "rb") && errno == ENOENT);
    puts("Virtual FLAC VFS: PASS");
}
#endif

int main(void)
{
    synth_tests();
#ifdef VFS_INTEGRATION_TEST
    integration();
#endif
    return 0;
}
