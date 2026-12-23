#include "flac_synth.h"
#include "ogg_opus_decoder.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CACHE_SIZE 64u
#define REPORT "/tmp/custom_dsp_vfs_codec.json"
#define EXPORT __attribute__((visibility("default")))

/* glibc before 2.33 only exported the version-taking stat entry points. */
#if defined(_STAT_VER)
#define LEGACY_STAT_VERSION _STAT_VER
#elif defined(__arm__) || defined(__i386__)
#define LEGACY_STAT_VERSION 3
#elif defined(__x86_64__)
#define LEGACY_STAT_VERSION 1
#else
#define LEGACY_STAT_VERSION 0
#endif

#define REAL_FUNCTIONS(X) \
    X(int, open, (const char *, int, ...)) \
    X(int, open64, (const char *, int, ...)) \
    X(int, __open_2, (const char *, int)) \
    X(int, __open64_2, (const char *, int)) \
    X(ssize_t, read, (int, void *, size_t)) \
    X(ssize_t, __read_chk, (int, void *, size_t, size_t)) \
    X(ssize_t, pread, (int, void *, size_t, off_t)) \
    X(ssize_t, pread64, (int, void *, size_t, off64_t)) \
    X(off_t, lseek, (int, off_t, int)) \
    X(off64_t, lseek64, (int, off64_t, int)) \
    X(int, close, (int)) \
    X(int, access, (const char *, int)) \
    X(int, fstatat, (int, const char *, struct stat *, int)) \
    X(int, fstatat64, (int, const char *, struct stat64 *, int)) \
    X(int, __fxstatat64, (int, int, const char *, struct stat64 *, int)) \
    X(int, stat, (const char *, struct stat *)) \
    X(int, stat64, (const char *, struct stat64 *)) \
    X(int, lstat, (const char *, struct stat *)) \
    X(int, lstat64, (const char *, struct stat64 *)) \
    X(int, __xstat, (int, const char *, struct stat *)) \
    X(int, __xstat64, (int, const char *, struct stat64 *)) \
    X(int, __lxstat, (int, const char *, struct stat *)) \
    X(int, __lxstat64, (int, const char *, struct stat64 *)) \
    X(int, __fxstat, (int, int, struct stat *)) \
    X(int, __fxstat64, (int, int, struct stat64 *)) \
    X(int, fstat, (int, struct stat *)) \
    X(int, fstat64, (int, struct stat64 *)) \
    X(struct dirent *, readdir, (DIR *)) \
    X(struct dirent64 *, readdir64, (DIR *)) \
    X(int, readdir_r, (DIR *, struct dirent *, struct dirent **)) \
    X(int, readdir64_r, (DIR *, struct dirent64 *, struct dirent64 **)) \
    X(FILE *, fopen, (const char *, const char *)) \
    X(FILE *, fopen64, (const char *, const char *)) \
    X(size_t, fread, (void *, size_t, size_t, FILE *)) \
    X(size_t, __fread_chk, (void *, size_t, size_t, size_t, FILE *)) \
    X(int, fseek, (FILE *, long, int)) \
    X(int, fseeko, (FILE *, off_t, int)) \
    X(int, fseeko64, (FILE *, off64_t, int)) \
    X(long, ftell, (FILE *)) \
    X(off_t, ftello, (FILE *)) \
    X(off64_t, ftello64, (FILE *)) \
    X(int, feof, (FILE *)) \
    X(int, ferror, (FILE *)) \
    X(void, rewind, (FILE *)) \
    X(void, clearerr, (FILE *)) \
    X(int, fileno, (FILE *)) \
    X(int, fclose, (FILE *))

#define DECLARE(type, name, args) static type (*real_##name) args;
REAL_FUNCTIONS(DECLARE)
#undef DECLARE

typedef struct handle {
    struct handle *next;
    pthread_mutex_t io_lock;
    /* Protected by the table lock, including for unlinked handles. */
    int refcount, audio_active;
    int fd;
    FILE *stream;
    int eof, error;
    struct stat64 source;
    uint64_t size, offset;
    ogg_opus_dec decoder;
    uint8_t *header, *frame;
    float *pcm;
    size_t header_len, frame_len;
    uint32_t cached_frame;
} handle;

typedef struct {
    char *path;
    struct stat64 source;
    uint64_t size;
    uint64_t stamp;
} metadata_cache;

typedef struct {
    const char *codec;
    int sample_rate, channels, active;
    long bitrate_kbps;
} codec_report;

static pthread_once_t resolver = PTHREAD_ONCE_INIT;
static pthread_once_t scope = PTHREAD_ONCE_INIT;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t report_lock = PTHREAD_MUTEX_INITIALIZER;
static handle *handles, *reported;
static codec_report pending_report;
static int report_dirty;
static metadata_cache cache[CACHE_SIZE];
static uint64_t cache_clock;
static int service;

static int media_service(const char *name)
{
    return !strcmp(name, "MediaStoreService") || !strcmp(name, "PlayerService");
}

static int daemon_media_service(void)
{
    char args[4096];
    int fd = real_open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    ssize_t n;
    size_t i = 0;
    if (fd < 0)
        return 0;
    n = real_read(fd, args, sizeof(args));
    real_close(fd);
    while (n > 0 && i < (size_t)n) {
        const char *end = memchr(args + i, '\0', (size_t)n - i);
        if (!end)
            break;
        if (i && media_service(args + i))
            return 1;
        i = (size_t)(end - args) + 1;
    }
    return 0;
}

static void check_scope(void)
{
    int saved = errno;
    const char *name = program_invocation_short_name;
    service = media_service(name) ||
        ((!strcmp(name, "hagodaemon.real") || !strcmp(name, "hagodaemon")) &&
         daemon_media_service());
    errno = saved;
}

static void resolve(void)
{
#define LOAD(type, name, args) do { \
    void *address = dlsym(RTLD_NEXT, #name); \
    memcpy(&real_##name, &address, sizeof(real_##name)); \
} while (0);
    REAL_FUNCTIONS(LOAD)
#undef LOAD
}

static void init(void)
{
    pthread_once(&resolver, resolve);
    if (program_invocation_short_name && *program_invocation_short_name)
        pthread_once(&scope, check_scope);
}

static int native_fstatat64(int fd, const char *path, struct stat64 *st, int flags)
{
    if (real_fstatat64)
        return real_fstatat64(fd, path, st, flags);
    if (real___fxstatat64)
        return real___fxstatat64(LEGACY_STAT_VERSION, fd, path, st, flags);
    errno = ENOSYS;
    return -1;
}

static int native_stat(const char *path, struct stat *st, int flags)
{
    if (!flags && real_stat)
        return real_stat(path, st);
    if (flags && real_lstat)
        return real_lstat(path, st);
    if (!flags && real___xstat)
        return real___xstat(LEGACY_STAT_VERSION, path, st);
    if (flags && real___lxstat)
        return real___lxstat(LEGACY_STAT_VERSION, path, st);
    return real_fstatat(AT_FDCWD, path, st, flags);
}

static int native_stat64(const char *path, struct stat64 *st, int flags)
{
    if (!flags && real_stat64)
        return real_stat64(path, st);
    if (flags && real_lstat64)
        return real_lstat64(path, st);
    return native_fstatat64(AT_FDCWD, path, st, flags);
}

static int same_file(const struct stat64 *a, const struct stat64 *b)
{
    return a->st_size == b->st_size && a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec;
}

static int disabled(const char *text)
{
    return !strcasecmp(text, "0") || !strcasecmp(text, "off") || !strcasecmp(text, "false");
}

/* Missing/unreadable config defaults to enabled. */
static int enabled(void)
{
    static const char *const switches[] = {"/contents/custom_dsp_off", "/data/custom_dsp/disabled",
                                           "/data/custom_dsp/disabled_mediaplayer"};
    static char last_path[PATH_MAX];
    static struct stat64 last;
    static int loaded, last_value;
    const char *path = getenv("CUSTOM_DSP_CONFIG");
    struct stat64 st;
    unsigned i;
    int value = 1;
    FILE *fp;
    char line[256];
    if (!service)
        return 0;
    for (i = 0; i < sizeof(switches) / sizeof(*switches); ++i)
        if (!native_stat64(switches[i], &st, AT_SYMLINK_NOFOLLOW))
            return 0;
    if (!path || !*path) {
        path = "/contents/WALKMAN/DSP/custom_dsp.ini";
        if (native_stat64(path, &st, 0))
            path = "/data/custom_dsp/custom_dsp.ini";
    }
    if (native_stat64(path, &st, 0) || !S_ISREG(st.st_mode))
        return 1;
    pthread_mutex_lock(&lock);
    if (loaded && !strcmp(path, last_path) && same_file(&st, &last)) {
        value = last_value;
        pthread_mutex_unlock(&lock);
        return value;
    }
    pthread_mutex_unlock(&lock);
    fp = real_fopen(path, "rb");
    if (!fp)
        return value;
    while (fgets(line, sizeof(line), fp)) {
        char *key = line + strspn(line, " \t");
        char *eq = strchr(key, '=');
        char *end;
        if (!eq)
            continue;
        end = eq;
        while (end > key && (end[-1] == ' ' || end[-1] == '\t'))
            --end;
        *end = '\0';
        if (!strcasecmp(key, "opus_ogg")) {
            char *setting = eq + 1 + strspn(eq + 1, " \t");
            setting[strcspn(setting, " \t\r\n;#")] = '\0';
            value = !disabled(setting);
        }
    }
    real_fclose(fp);
    if (strlen(path) < sizeof(last_path)) {
        pthread_mutex_lock(&lock);
        strcpy(last_path, path);
        last = st;
        last_value = value;
        loaded = 1;
        pthread_mutex_unlock(&lock);
    }
    return value;
}

static int suffix(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n >= e && !strcasecmp(name + n - e, ext);
}

static int promote(DIR *dir, const char *name, unsigned type, size_t capacity)
{
    char candidate[sizeof(((struct dirent64 *)0)->d_name)];
    struct stat64 st;
    size_t len;
    int yes, saved = errno;
    if (!service || (type != DT_REG && type != DT_UNKNOWN) ||
        (!suffix(name, ".opus") && !suffix(name, ".ogg") && !suffix(name, ".oga")))
        return 0;
    len = strlen(name);
    if (len + 5u >= capacity || len + 5u >= sizeof(candidate))
        return 0;
    yes = enabled();
    if (yes) {
        memcpy(candidate, name, len);
        memcpy(candidate + len, ".flac", 6);
        yes = native_fstatat64(dirfd(dir), candidate, &st, AT_SYMLINK_NOFOLLOW) == -1 &&
              errno == ENOENT;
    }
    errno = saved;
    return yes;
}

/* libc's readdir storage is a packed variable-length record, not a full struct. */
#define DIRECTORY_HOOKS(name, name_r, type) \
EXPORT struct type *name(DIR *dir) \
{ \
    static __thread struct type copy; \
    struct type *entry; \
    init(); \
    entry = real_##name(dir); \
    if (!entry || !promote(dir, entry->d_name, entry->d_type, sizeof(copy.d_name))) \
        return entry; \
    memcpy(&copy, entry, offsetof(struct type, d_name) + strlen(entry->d_name) + 1); \
    strcat(copy.d_name, ".flac"); \
    copy.d_reclen = (unsigned short)(offsetof(struct type, d_name) + strlen(copy.d_name) + 1); \
    return &copy; \
} \
EXPORT int name_r(DIR *dir, struct type *entry, struct type **result) \
{ \
    int status; \
    init(); \
    status = real_##name_r(dir, entry, result); \
    if (!status && *result && promote(dir, entry->d_name, entry->d_type, sizeof(entry->d_name))) { \
        strcat(entry->d_name, ".flac"); \
        entry->d_reclen = (unsigned short)(offsetof(struct type, d_name) + strlen(entry->d_name) + 1); \
    } \
    return status; \
}
DIRECTORY_HOOKS(readdir, readdir_r, dirent)
DIRECTORY_HOOKS(readdir64, readdir64_r, dirent64)

static int resolve_path(const char *path, char real[PATH_MAX], struct stat64 *st)
{
    size_t len;
    if (!service || (!suffix(path, ".opus.flac") && !suffix(path, ".ogg.flac") &&
                     !suffix(path, ".oga.flac")) || !enabled())
        return 0;
    len = strlen(path) - 5u;
    if (len >= PATH_MAX || !native_stat64(path, st, AT_SYMLINK_NOFOLLOW) || errno != ENOENT)
        return 0;
    memcpy(real, path, len);
    real[len] = '\0';
    return !native_stat64(real, st, 0) && S_ISREG(st->st_mode);
}

static void release(handle *h)
{
    ogg_opus_dec_close(&h->decoder);
    free(h->header);
    free(h->frame);
    free(h->pcm);
}

static int prepare(handle *h, const char *path)
{
    ogg_opus_dec *dec = &h->decoder;
    if (ogg_opus_dec_open(dec, path) ||
        flac_vfs_build_header(dec->total_samples, dec->channels, dec->sample_rate,
                              dec->comments, dec->lengths, dec->count,
                              &h->header, &h->header_len)) {
        release(h);
        return -1;
    }
    h->cached_frame = UINT32_MAX;
    h->size = h->header_len + flac_vfs_total_audio_bytes(dec->total_samples,
                                                         dec->channels, dec->sample_rate);
    return 0;
}

/* Called under lock. Returns a match or the replacement slot. */
static metadata_cache *cache_slot(const char *path, const struct stat64 *st, int *found)
{
    metadata_cache *oldest = cache;
    unsigned i;
    for (i = 0; i < CACHE_SIZE; ++i) {
        metadata_cache *entry = &cache[i];
        if (entry->path && !strcmp(path, entry->path) && same_file(st, &entry->source)) {
            *found = 1;
            return entry;
        }
        if (entry->stamp < oldest->stamp)
            oldest = entry;
    }
    *found = 0;
    return oldest;
}

static int virtual_stat(const char *path, char real[PATH_MAX], struct stat64 *st)
{
    metadata_cache *entry;
    handle temp = {0};
    char *copy, *evicted = NULL;
    int found;
    if (!resolve_path(path, real, st))
        return 0;
    pthread_mutex_lock(&lock);
    entry = cache_slot(real, st, &found);
    if (found) {
        entry->stamp = ++cache_clock;
        st->st_size = (off64_t)entry->size;
    }
    pthread_mutex_unlock(&lock);
    if (found)
        return 1;
    if (prepare(&temp, real))
        return 0;
    copy = strdup(real);
    if (copy) {
        pthread_mutex_lock(&lock);
        entry = cache_slot(real, st, &found);
        if (!found) {
            evicted = entry->path;
            entry->path = copy;
            entry->source = *st;
            entry->size = temp.size;
            copy = NULL;
        }
        entry->stamp = ++cache_clock;
        pthread_mutex_unlock(&lock);
    }
    free(evicted);
    free(copy);
    st->st_size = (off64_t)temp.size;
    release(&temp);
    return 1;
}

static int lookup_stat(const char *path, struct stat64 *st)
{
    char real[PATH_MAX];
    int found, saved = errno;
    if (!service)
        return 0;
    found = virtual_stat(path, real, st);
    errno = saved;
    return found;
}

static int resize_stat(struct stat *st, uint64_t size)
{
    off_t value = (off_t)size;
    if (value < 0 || (uint64_t)value != size) {
        errno = EOVERFLOW;
        return -1;
    }
    st->st_size = value;
    return 0;
}

#define STAT_HOOK(name, flags) \
EXPORT int name(const char *path, struct stat *st) \
{ \
    struct stat64 virtual; char real[PATH_MAX]; int status; \
    init(); \
    if (lookup_stat(path, &virtual)) { \
        memcpy(real, path, strlen(path) - 5u); real[strlen(path) - 5u] = '\0'; \
        status = native_stat(real, st, 0); \
        return status ? status : resize_stat(st, (uint64_t)virtual.st_size); \
    } \
    return native_stat(path, st, flags); \
}
STAT_HOOK(stat, 0)
STAT_HOOK(lstat, AT_SYMLINK_NOFOLLOW)

#define STAT64_HOOK(name, flags) \
EXPORT int name(const char *path, struct stat64 *st) \
{ \
    init(); \
    return lookup_stat(path, st) ? 0 : native_stat64(path, st, flags); \
}
STAT64_HOOK(stat64, 0)
STAT64_HOOK(lstat64, AT_SYMLINK_NOFOLLOW)

#define XSTAT_HOOK(name, type, convert) \
EXPORT int name(int version, const char *path, struct type *st) \
{ \
    struct stat64 virtual; char real[PATH_MAX]; int result; \
    init(); \
    if (!lookup_stat(path, &virtual)) return real_##name(version, path, st); \
    memcpy(real, path, strlen(path) - 5u); real[strlen(path) - 5u] = '\0'; \
    result = real_##name(version, real, st); \
    return result ? result : convert(st, (uint64_t)virtual.st_size); \
}
static int resize_stat64(struct stat64 *st, uint64_t size)
{
    st->st_size = (off64_t)size;
    return 0;
}
XSTAT_HOOK(__xstat, stat, resize_stat)
XSTAT_HOOK(__lxstat, stat, resize_stat)
XSTAT_HOOK(__xstat64, stat64, resize_stat64)
XSTAT_HOOK(__lxstat64, stat64, resize_stat64)

EXPORT int access(const char *path, int mode)
{
    struct stat64 st;
    char real[PATH_MAX];
    init();
    if (lookup_stat(path, &st)) {
        if (mode & (W_OK | X_OK)) { errno = EACCES; return -1; }
        memcpy(real, path, strlen(path) - 5u);
        real[strlen(path) - 5u] = '\0';
        return real_access(real, mode);
    }
    return real_access(path, mode);
}

static handle *find_fd(int fd)
{
    handle *h;
    for (h = handles; h && h->fd != fd; h = h->next) {}
    return h;
}

static handle *find_stream(FILE *fp)
{
    handle *h;
    for (h = handles; h && h->stream != fp; h = h->next) {}
    return h;
}

static handle *acquire_fd(int fd)
{
    handle *h;
    pthread_mutex_lock(&lock);
    h = find_fd(fd);
    if (h) ++h->refcount;
    pthread_mutex_unlock(&lock);
    return h;
}

static handle *acquire_stream(FILE *fp)
{
    handle *h;
    pthread_mutex_lock(&lock);
    h = find_stream(fp);
    if (h) ++h->refcount;
    pthread_mutex_unlock(&lock);
    return h;
}

static void release_ref(handle *h)
{
    int last, saved = errno;
    pthread_mutex_lock(&lock);
    last = --h->refcount == 0;
    pthread_mutex_unlock(&lock);
    if (last) {
        release(h);
        pthread_mutex_destroy(&h->io_lock);
        free(h);
    }
    errno = saved;
}

static void unlock_io(handle *h)
{
    pthread_mutex_unlock(&h->io_lock);
    release_ref(h);
}

static void insert_handle(handle *h)
{
    pthread_mutex_lock(&lock);
    h->next = handles;
    handles = h;
    pthread_mutex_unlock(&lock);
}

static handle *create_handle(const char *path, int flags, const char *mode)
{
    char real[PATH_MAX];
    struct stat64 st;
    handle *h;
    if (!resolve_path(path, real, &st))
        return NULL;
    h = calloc(1, sizeof(*h));
    if (!h)
        return NULL;
    if (pthread_mutex_init(&h->io_lock, NULL)) {
        free(h);
        return NULL;
    }
    h->refcount = 1;
    if (prepare(h, real))
        goto fail_mutex;
    h->fd = real_open("/dev/null", O_RDONLY | (flags & (O_CLOEXEC | O_NONBLOCK)));
    if (h->fd < 0)
        goto fail;
    if (mode) {
        h->stream = fdopen(h->fd, "rb");
        if (!h->stream) {
            real_close(h->fd);
            goto fail;
        }
    }
    h->source = st;
    return h;
fail:
    release(h);
fail_mutex:
    pthread_mutex_destroy(&h->io_lock);
    free(h);
    return NULL;
}

static int takes_mode(int flags)
{
    return (flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE;
}

static int virtual_open(const char *path, int flags)
{
    handle *h;
    int fd = -1, saved = errno;
    if (service && !(flags & (O_ACCMODE | O_CREAT | O_DIRECTORY | O_PATH | O_TRUNC))) {
        h = create_handle(path, flags, NULL);
        if (h) {
            fd = h->fd;
            insert_handle(h);
        }
    }
    errno = saved;
    return fd;
}

#define OPEN_HOOK(name) \
EXPORT int name(const char *path, int flags, ...) \
{ \
    int fd; \
    init(); \
    if (takes_mode(flags)) { \
        va_list args; mode_t mode; \
        va_start(args, flags); mode = va_arg(args, mode_t); va_end(args); \
        return real_##name(path, flags, mode); \
    } \
    fd = virtual_open(path, flags); \
    return fd >= 0 ? fd : real_##name(path, flags); \
}
OPEN_HOOK(open)
OPEN_HOOK(open64)

#define OPEN_2_HOOK(name) \
EXPORT int name(const char *path, int flags) \
{ \
    int fd; \
    init(); \
    if (takes_mode(flags)) return real_##name(path, flags); \
    fd = virtual_open(path, flags); \
    return fd >= 0 ? fd : real_##name(path, flags); \
}
OPEN_2_HOOK(__open_2)
OPEN_2_HOOK(__open64_2)

static int report(const codec_report *state)
{
    char output[192];
    char path[] = REPORT ".tmp.XXXXXX";
    int saved = errno, fd, n, published = 0;
    n = snprintf(output, sizeof(output),
                 "{\"active\":%s,\"codec\":\"%s\",\"sample_rate\":%d,\"channels\":%d,"
                 "\"bits\":24,\"bitrate_kbps\":%ld}\n",
                 state->active ? "true" : "false", state->codec, state->sample_rate,
                 state->channels, state->bitrate_kbps);
    if (n > 0 && (size_t)n < sizeof(output)) {
        fd = mkstemp(path);
        if (fd >= 0) {
            ssize_t written = write(fd, output, (size_t)n);
            int closed = real_close(fd);
            if (written == n && !closed && !rename(path, REPORT))
                published = 1;
            else
                unlink(path);
        }
    }
    errno = saved;
    return published;
}

/* Called under lock. The decoder's codec name is a string literal. */
static void queue_report(const handle *h, int active)
{
    const ogg_opus_dec *d = &h->decoder;
    pending_report = (codec_report){d->codec, d->sample_rate, d->channels, active, d->bitrate_kbps};
    report_dirty = 1;
}

static void publish_report(void)
{
    codec_report state;
    int dirty;
    /* Serialize snapshot and rename so an older update cannot overwrite a handover. */
    pthread_mutex_lock(&report_lock);
    pthread_mutex_lock(&lock);
    state = pending_report;
    dirty = report_dirty;
    report_dirty = 0;
    pthread_mutex_unlock(&lock);
    if (dirty && !report(&state)) {
        pthread_mutex_lock(&lock);
        report_dirty = 1;
        pthread_mutex_unlock(&lock);
    }
    pthread_mutex_unlock(&report_lock);
}

static void mark_audio_active(handle *h)
{
    int publish = 0;
    pthread_mutex_lock(&lock);
    /* An in-flight read can finish after close, even if its fd was reused. */
    if (find_fd(h->fd) == h) {
        h->audio_active = 1;
        if (reported != h) {
            reported = h;
            queue_report(h, 1);
        }
        publish = report_dirty;
    }
    pthread_mutex_unlock(&lock);
    if (publish)
        publish_report();
}

static ssize_t transfer(handle *h, void *dst, size_t count, uint64_t offset)
{
    size_t done = 0;
    uint8_t *out = dst;
    if (count > (size_t)SSIZE_MAX)
        count = (size_t)SSIZE_MAX;
    while (done < count && offset < h->size) {
        const uint8_t *data;
        size_t in, avail;
        if (offset < h->header_len) {
            data = h->header;
            in = (size_t)offset;
            avail = h->header_len - in;
        } else {
            ogg_opus_dec *d = &h->decoder;
            uint64_t audio = offset - h->header_len, base;
            uint32_t index, nsamples;
            if (flac_vfs_find_frame(audio, d->total_samples, d->channels, d->sample_rate,
                                   &index, &base)) {
                errno = EIO;
                return done ? (ssize_t)done : -1;
            }
            if (h->cached_frame != index) {
                if (!h->frame) h->frame = malloc(FLAC_VFS_MAX_FRAME);
                if (!h->pcm) h->pcm = malloc(FLAC_VFS_BLOCK_SIZE * (unsigned)d->channels * sizeof(float));
                if (!h->frame || !h->pcm) {
                    errno = ENOMEM;
                    return done ? (ssize_t)done : -1;
                }
                if (ogg_opus_dec_read_frame(d, index, h->pcm, &nsamples)) {
                    errno = EIO;
                    return done ? (ssize_t)done : -1;
                }
                h->frame_len = flac_vfs_encode_frame_24(index, nsamples, d->channels,
                    d->sample_rate, h->pcm, h->frame, FLAC_VFS_MAX_FRAME);
                h->cached_frame = index;
                if (h->frame_len)
                    mark_audio_active(h);
            }
            data = h->frame;
            in = (size_t)(audio - base);
            if (in >= h->frame_len) {
                errno = EIO;
                return done ? (ssize_t)done : -1;
            }
            avail = h->frame_len - in;
        }
        if (avail > count - done)
            avail = count - done;
        memcpy(out + done, data + in, avail);
        done += avail;
        offset += avail;
    }
    return (ssize_t)done;
}

EXPORT ssize_t read(int fd, void *dst, size_t count)
{
    handle *h;
    ssize_t n;
    init();
    if (!service)
        return real_read(fd, dst, count);
    h = acquire_fd(fd);
    if (!h)
        return real_read(fd, dst, count);
    pthread_mutex_lock(&h->io_lock);
    n = transfer(h, dst, count, h->offset);
    if (n > 0) h->offset += (uint64_t)n;
    unlock_io(h);
    return n;
}

EXPORT ssize_t __read_chk(int fd, void *dst, size_t count, size_t capacity)
{
    init();
    if (count > capacity) return real___read_chk(fd, dst, count, capacity);
    return read(fd, dst, count);
}

#define PREAD_HOOK(name, type) \
EXPORT ssize_t name(int fd, void *dst, size_t count, type offset) \
{ \
    handle *h; ssize_t n = -1; \
    init(); \
    if (!service) return real_##name(fd, dst, count, offset); \
    h = acquire_fd(fd); \
    if (!h) return real_##name(fd, dst, count, offset); \
    pthread_mutex_lock(&h->io_lock); \
    if (offset < 0) errno = EINVAL; \
    else n = transfer(h, dst, count, (uint64_t)offset); \
    unlock_io(h); \
    return n; \
}
PREAD_HOOK(pread, off_t)
PREAD_HOOK(pread64, off64_t)

static int64_t seek_to(handle *h, int64_t offset, int whence, uint64_t max)
{
    uint64_t to, base;
    if (whence == SEEK_SET) base = 0;
    else if (whence == SEEK_CUR) base = h->offset;
    else if (whence == SEEK_END) base = h->size;
    else { errno = EINVAL; return -1; }
    if (offset < 0) {
        uint64_t backwards = 1u + (uint64_t)(-(offset + 1));
        if (backwards > base) { errno = EINVAL; return -1; }
        to = base - backwards;
    } else {
        to = base + (uint64_t)offset;
    }
    if (to > max) { errno = EOVERFLOW; return -1; }
    h->offset = to;
    h->eof = 0;
    return (int64_t)to;
}

#define LSEEK_HOOK(name, type) \
EXPORT type name(int fd, type offset, int whence) \
{ \
    handle *h; type pos; \
    init(); \
    if (!service) return real_##name(fd, offset, whence); \
    h = acquire_fd(fd); \
    if (!h) return real_##name(fd, offset, whence); \
    pthread_mutex_lock(&h->io_lock); \
    pos = (type)seek_to(h, offset, whence, sizeof(type) == 4 ? INT32_MAX : INT64_MAX); \
    unlock_io(h); \
    return pos; \
}
LSEEK_HOOK(lseek, off_t)
LSEEK_HOOK(lseek64, off64_t)

static int native_fstat(int fd, struct stat *st)
{
    if (real_fstat)
        return real_fstat(fd, st);
    if (real___fxstat)
        return real___fxstat(LEGACY_STAT_VERSION, fd, st);
    return real_fstatat(fd, "", st, AT_EMPTY_PATH);
}

static int native_fstat64(int fd, struct stat64 *st)
{
    if (real_fstat64)
        return real_fstat64(fd, st);
    if (real___fxstat64)
        return real___fxstat64(LEGACY_STAT_VERSION, fd, st);
    return native_fstatat64(fd, "", st, AT_EMPTY_PATH);
}

static int resize_fd_stat(handle *h, struct stat *st)
{
    const struct stat64 *source = &h->source;
    memset(st, 0, sizeof(*st));
    st->st_dev = source->st_dev; st->st_ino = (ino_t)source->st_ino;
    st->st_mode = source->st_mode; st->st_nlink = source->st_nlink;
    st->st_uid = source->st_uid; st->st_gid = source->st_gid;
    st->st_atim = source->st_atim; st->st_mtim = source->st_mtim; st->st_ctim = source->st_ctim;
    st->st_blksize = source->st_blksize; st->st_blocks = (blkcnt_t)source->st_blocks;
    return resize_stat(st, h->size);
}

static int resize_fd_stat64(handle *h, struct stat64 *st)
{
    *st = h->source;
    return resize_stat64(st, h->size);
}

#define FSTAT_HOOK(name, type, convert) \
EXPORT int name(int fd, struct type *st) \
{ \
    handle *h; int result; \
    init(); \
    if (!service) return native_##name(fd, st); \
    h = acquire_fd(fd); \
    if (!h) return native_##name(fd, st); \
    result = convert(h, st); \
    release_ref(h); \
    return result; \
}
FSTAT_HOOK(fstat, stat, resize_fd_stat)
FSTAT_HOOK(fstat64, stat64, resize_fd_stat64)

#define FXSTAT_HOOK(name, type, convert) \
EXPORT int name(int version, int fd, struct type *st) \
{ \
    handle *h; int result; \
    init(); \
    if (!service) return real_##name(version, fd, st); \
    h = acquire_fd(fd); \
    result = real_##name(version, fd, st); \
    if (h) { \
        if (!result) result = convert(h, st); \
        release_ref(h); \
    } \
    return result; \
}
FXSTAT_HOOK(__fxstat, stat, resize_fd_stat)
FXSTAT_HOOK(__fxstat64, stat64, resize_fd_stat64)

/* Called under lock. The closer takes ownership of the table reference. */
static int remove_handle(handle *h)
{
    handle **entry = &handles, *next;
    while (*entry != h)
        entry = &(*entry)->next;
    *entry = h->next;
    if (reported != h)
        return 0;
    for (next = handles; next && !next->audio_active; next = next->next) {}
    reported = next;
    queue_report(next ? next : h, next != NULL);
    return 1;
}

EXPORT int close(int fd)
{
    handle *h;
    int publish = 0;
    init();
    if (service) {
        pthread_mutex_lock(&lock);
        h = find_fd(fd);
        if (h) publish = remove_handle(h);
        pthread_mutex_unlock(&lock);
        if (publish) publish_report();
        if (h) release_ref(h);
    }
    return real_close(fd);
}

static FILE *virtual_fopen(const char *path, const char *mode)
{
    FILE *fp = NULL;
    handle *h;
    int saved = errno;
    if (service && mode[0] == 'r' && !strchr(mode, '+')) {
        h = create_handle(path, strchr(mode, 'e') ? O_CLOEXEC : 0, mode);
        if (h) {
            fp = h->stream;
            insert_handle(h);
        }
    }
    errno = saved;
    return fp;
}

#define FOPEN_HOOK(name) \
EXPORT FILE *name(const char *path, const char *mode) \
{ \
    FILE *fp; \
    init(); \
    fp = virtual_fopen(path, mode); \
    return fp ? fp : real_##name(path, mode); \
}
FOPEN_HOOK(fopen)
FOPEN_HOOK(fopen64)

EXPORT size_t fread(void *dst, size_t size, size_t count, FILE *fp)
{
    handle *h;
    size_t result = 0;
    init();
    if (!service) return real_fread(dst, size, count, fp);
    h = acquire_stream(fp);
    if (!h) return real_fread(dst, size, count, fp);
    pthread_mutex_lock(&h->io_lock);
    if (size && count) {
        if (count > SIZE_MAX / size) {
            errno = EOVERFLOW;
            h->error = 1;
        } else {
            size_t requested = size * count;
            ssize_t n = transfer(h, dst, requested, h->offset);
            if (n > 0) {
                h->offset += (uint64_t)n;
                result = (size_t)n / size;
            }
            if (n < 0 || (size_t)n < requested) {
                if (h->offset >= h->size) h->eof = 1;
                else h->error = 1;
            }
        }
    }
    unlock_io(h);
    return result;
}

EXPORT size_t __fread_chk(void *dst, size_t capacity, size_t size, size_t count, FILE *fp)
{
    init();
    if (size && count > capacity / size) return real___fread_chk(dst, capacity, size, count, fp);
    return fread(dst, size, count, fp);
}

#define FSEEK_HOOK(name, type) \
EXPORT int name(FILE *fp, type offset, int whence) \
{ \
    handle *h; int result; \
    init(); \
    if (!service) return real_##name(fp, offset, whence); \
    h = acquire_stream(fp); \
    if (!h) return real_##name(fp, offset, whence); \
    pthread_mutex_lock(&h->io_lock); \
    result = seek_to(h, offset, whence, sizeof(type) == 4 ? INT32_MAX : INT64_MAX) < 0 ? -1 : 0; \
    unlock_io(h); \
    return result; \
}
FSEEK_HOOK(fseek, long)
FSEEK_HOOK(fseeko, off_t)
FSEEK_HOOK(fseeko64, off64_t)

#define FTELL_HOOK(name, type) \
EXPORT type name(FILE *fp) \
{ \
    handle *h; type result = -1; \
    init(); \
    if (!service) return real_##name(fp); \
    h = acquire_stream(fp); \
    if (!h) return real_##name(fp); \
    pthread_mutex_lock(&h->io_lock); \
    if (h->offset > (uint64_t)(sizeof(type) == 4 ? INT32_MAX : INT64_MAX)) errno = EOVERFLOW; \
    else result = (type)h->offset; \
    unlock_io(h); \
    return result; \
}
FTELL_HOOK(ftell, long)
FTELL_HOOK(ftello, off_t)
FTELL_HOOK(ftello64, off64_t)

#define STREAM_QUERY(name, field) \
EXPORT int name(FILE *fp) \
{ \
    handle *h; int result; \
    init(); \
    if (!service) return real_##name(fp); \
    h = acquire_stream(fp); \
    if (!h) return real_##name(fp); \
    pthread_mutex_lock(&h->io_lock); \
    result = h->field; \
    unlock_io(h); \
    return result; \
}
STREAM_QUERY(feof, eof)
STREAM_QUERY(ferror, error)
STREAM_QUERY(fileno, fd)

#define STREAM_RESET(name, action) \
EXPORT void name(FILE *fp) \
{ \
    handle *h; \
    init(); \
    h = service ? acquire_stream(fp) : NULL; \
    if (!h) { real_##name(fp); return; } \
    pthread_mutex_lock(&h->io_lock); \
    action; h->error = h->eof = 0; \
    unlock_io(h); \
}
STREAM_RESET(rewind, h->offset = 0)
STREAM_RESET(clearerr, (void)0)

EXPORT int fclose(FILE *fp)
{
    handle *h;
    int publish = 0;
    init();
    if (service) {
        pthread_mutex_lock(&lock);
        h = find_stream(fp);
        if (h) publish = remove_handle(h);
        pthread_mutex_unlock(&lock);
        if (publish) publish_report();
        if (h) release_ref(h);
    }
    return real_fclose(fp);
}
