/*
 * Minimal pure-C99 drop-in replacement for Sony /bin/logwrapper (NW-A40/A50).
 * Compiles as a pure Linux ARM EABI -static -nostdlib binary (no PT_INTERP,
 * no ld.so, bypassing /etc/ld.so.preload) to eliminate ~900 KB/process RSS
 * overhead from unused C++/pthread/glibc_bridge/libc_stubs dependencies.
 */

#ifdef LOGWRAPPER_HOST_TEST

#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define lw_strlen strlen
#define lw_strcmp strcmp
#define lw_strncmp strncmp
#define lw_memset memset
#define lw_memcpy memcpy
#define lw_memmove memmove

#else /* !LOGWRAPPER_HOST_TEST */

#include <stddef.h>
#include <stdint.h>

void *memset(void *dst, int c, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);

static size_t lw_strlen(const char *s)
{
    size_t n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static int lw_strcmp(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static int lw_strncmp(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i] || a[i] == '\0') {
            return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
        }
    }
    return 0;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    size_t i;
    for (i = 0; i < n; i++) {
        d[i] = (unsigned char)c;
    }
    return dst;
}

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;
    for (i = 0; i < n; i++) {
        d[i] = s[i];
    }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    size_t i;
    if (d < s) {
        for (i = 0; i < n; i++) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (i = n; i > 0; i--) {
            d[i - 1] = s[i - 1];
        }
    }
    return dst;
}

#define lw_memset memset
#define lw_memcpy memcpy
#define lw_memmove memmove

#endif /* LOGWRAPPER_HOST_TEST */

#define LW_AID_LOG 1003
#define LW_BUF_SIZE 4096

enum {
    LW_LOG_DEBUG = 3,
    LW_LOG_INFO = 4,
    LW_LOG_ERROR = 6
};

typedef struct lw_args {
    int segv;
    int child_argc;
    char **child_argv;
} lw_args_t;

typedef void (*lw_line_cb_t)(const char *tag, const char *line, void *ctx);

static const char LW_USAGE_MSG[] =
    "Usage: logwrapper [-d] BINARY [ARGS ...]\n"
    "\n"
    "Forks and executes BINARY ARGS, redirecting stdout and stderr to\n"
    "the Android logging system. Tag is set to BINARY, priority is\n"
    "always LOG_INFO.\n"
    "\n"
    "-d: Causes logwrapper to SIGSEGV when BINARY terminates\n"
    "    fault address is set to the status of wait()\n";

static int lw_parse_args(int argc, char **argv, lw_args_t *out)
{
    int segv = 0;

    if (argc <= 1 || argv == NULL || out == NULL) {
        return -1;
    }
    if (argv[1] != NULL && lw_strncmp(argv[1], "-d", 2) == 0) {
        segv = 1;
        argv++;
    }
    if ((argc - segv) <= 1) {
        return -1;
    }
    out->segv = segv;
    out->child_argc = argc - segv - 1;
    out->child_argv = &argv[1];
    return 0;
}

static const char *lw_basename_ptr(const char *path)
{
    const char *slash;
    const char *p;

    if (path == NULL || path[0] == '\0') {
        return path;
    }
    slash = NULL;
    for (p = path; *p != '\0'; p++) {
        if (*p == '/') {
            slash = p;
        }
    }
    if (slash == NULL) {
        return path;
    }
    if (slash[1] == '\0') {
        return path;
    }
    return slash + 1;
}

static int lw_is_radio_tag(const char *tag)
{
    if (tag == NULL) {
        return 0;
    }
    if (lw_strcmp(tag, "HTC_RIL") == 0 ||
        lw_strncmp(tag, "RIL", 3) == 0 ||
        lw_strcmp(tag, "AT") == 0 ||
        lw_strcmp(tag, "GSM") == 0 ||
        lw_strcmp(tag, "STK") == 0 ||
        lw_strcmp(tag, "CDMA") == 0 ||
        lw_strcmp(tag, "PHONE") == 0 ||
        lw_strcmp(tag, "SMS") == 0) {
        return 1;
    }
    return 0;
}

typedef enum lw_wait_kind {
    LW_WAIT_EXITED_ZERO = 0,
    LW_WAIT_EXITED_NONZERO,
    LW_WAIT_SIGNALED,
    LW_WAIT_STOPPED,
    LW_WAIT_UNKNOWN
} lw_wait_kind_t;

typedef struct lw_wait_outcome {
    lw_wait_kind_t kind;
    int value;
    int should_exit;
    int exit_code;
    int should_segv;
} lw_wait_outcome_t;

static lw_wait_outcome_t lw_decode_wait_status(int status, int segv)
{
    lw_wait_outcome_t res;
    int sig = status & 0x7f;

    lw_memset(&res, 0, sizeof(res));
    if (sig == 0) {
        int code = (status >> 8) & 0xff;
        res.value = code;
        if (code == 0) {
            res.kind = LW_WAIT_EXITED_ZERO;
        } else {
            res.kind = LW_WAIT_EXITED_NONZERO;
            if (!segv) {
                res.should_exit = 1;
                res.exit_code = code;
            }
        }
    } else if (((signed char)(sig + 1) >> 1) > 0) {
        res.kind = LW_WAIT_SIGNALED;
        res.value = sig;
    } else if ((status & 0xff) == 0x7f) {
        res.kind = LW_WAIT_STOPPED;
        res.value = (status >> 8) & 0xff;
    } else {
        res.kind = LW_WAIT_UNKNOWN;
    }

    res.should_segv = segv ? 1 : 0;
    return res;
}

static size_t lw_process_chunk(char *buf, size_t sz, size_t nread,
                               const char *tag, lw_line_cb_t emit, void *ctx)
{
    size_t total = sz + nread;
    size_t a = 0;
    size_t i;

    for (i = 0; i < total; i++) {
        if (buf[i] == '\r') {
            buf[i] = '\0';
        } else if (buf[i] == '\n') {
            buf[i] = '\0';
            emit(tag, &buf[a], ctx);
            a = i + 1;
        }
    }

    if (total == (LW_BUF_SIZE - 1) && a == 0) {
        buf[LW_BUF_SIZE - 1] = '\0';
        emit(tag, buf, ctx);
        return 0;
    }
    if (a == total) {
        return 0;
    }
    if (a > 0) {
        size_t rem = total - a;
        lw_memmove(buf, &buf[a], rem);
        return rem;
    }
    return total;
}

static size_t lw_format_int(char *buf, size_t cap, int val)
{
    char tmp[16];
    size_t n = 0;
    size_t out = 0;
    unsigned int u;

    if (buf == NULL || cap == 0) {
        return 0;
    }
    if (val < 0) {
        if (cap > 1) {
            buf[out++] = '-';
        }
        u = 0U - (unsigned int)val;
    } else {
        u = (unsigned int)val;
    }
    do {
        tmp[n++] = (char)('0' + (u % 10U));
        u /= 10U;
    } while (u != 0U && n < sizeof(tmp));

    while (n > 0 && out + 1 < cap) {
        buf[out++] = tmp[--n];
    }
    buf[out] = '\0';
    return out;
}

static int lw_format_pts_path(char *buf, size_t cap, unsigned int ptn)
{
    static const char prefix[] = "/dev/pts/";
    char tmp[16];
    size_t plen = sizeof(prefix) - 1;
    size_t n = 0;
    size_t i;

    if (buf == NULL || cap <= plen) {
        return -1;
    }
    do {
        tmp[n++] = (char)('0' + (ptn % 10U));
        ptn /= 10U;
    } while (ptn != 0U && n < sizeof(tmp));

    if (plen + n + 1 > cap) {
        return -1;
    }
    lw_memcpy(buf, prefix, plen);
    for (i = 0; i < n; i++) {
        buf[plen + i] = tmp[n - 1 - i];
    }
    buf[plen + n] = '\0';
    return 0;
}

static int lw_path_join(char *buf, size_t cap,
                        const char *dir, size_t dir_len, const char *cmd)
{
    size_t cmd_len;
    size_t need_slash;
    size_t pos = 0;

    if (buf == NULL || cmd == NULL || cmd[0] == '\0') {
        return -1;
    }
    cmd_len = lw_strlen(cmd);
    if (dir == NULL || dir_len == 0) {
        if (2 + cmd_len + 1 > cap) {
            return -1;
        }
        buf[pos++] = '.';
        buf[pos++] = '/';
        lw_memcpy(&buf[pos], cmd, cmd_len + 1);
        return 0;
    }
    need_slash = (dir[dir_len - 1] == '/') ? 0U : 1U;
    if (dir_len + need_slash + cmd_len + 1 > cap) {
        return -1;
    }
    lw_memcpy(buf, dir, dir_len);
    pos = dir_len;
    if (need_slash) {
        buf[pos++] = '/';
    }
    lw_memcpy(&buf[pos], cmd, cmd_len + 1);
    return 0;
}

#ifndef LOGWRAPPER_HOST_TEST

#define LW_NR_FORK         2
#define LW_NR_READ         3
#define LW_NR_WRITE        4
#define LW_NR_OPEN         5
#define LW_NR_CLOSE        6
#define LW_NR_EXECVE       11
#define LW_NR_KILL         37
#define LW_NR_IOCTL        54
#define LW_NR_DUP2         63
#define LW_NR_WAIT4        114
#define LW_NR_WRITEV       146
#define LW_NR_RT_SIGRETURN 173
#define LW_NR_RT_SIGACTION 174
#define LW_NR_SETUID32     213
#define LW_NR_SETGID32     214
#define LW_NR_EXIT_GROUP   248

#define LW_O_WRONLY        1
#define LW_O_RDWR          2
#define LW_EINTR           4
#define LW_SIGHUP          1
#define LW_SIGINT          2
#define LW_SIGTERM         15
#define LW_SA_RESTORER     0x04000000UL
#define LW_SA_RESTART      0x10000000UL
#define LW_TIOCGPTN        0x80045430UL
#define LW_TIOCSPTLCK      0x40045431UL

struct lw_iovec {
    void *iov_base;
    size_t iov_len;
};

struct lw_k_sigaction {
    void (*sa_handler)(int);
    unsigned long sa_flags;
    void (*sa_restorer)(void);
    unsigned long sa_mask[2];
};

static inline long lw_syscall0(long nr)
{
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0");
    __asm__ volatile("svc #0" : "=r"(r0) : "r"(r7) : "memory");
    return r0;
}

static inline long lw_syscall1(long nr, long a0)
{
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r7) : "memory");
    return r0;
}

static inline long lw_syscall2(long nr, long a0, long a1)
{
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r7) : "memory");
    return r0;
}

static inline long lw_syscall3(long nr, long a0, long a1, long a2)
{
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static inline long lw_syscall4(long nr, long a0, long a1, long a2, long a3)
{
    register long r7 __asm__("r7") = nr;
    register long r0 __asm__("r0") = a0;
    register long r1 __asm__("r1") = a1;
    register long r2 __asm__("r2") = a2;
    register long r3 __asm__("r3") = a3;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r7) : "memory");
    return r0;
}

static long lw_sys_open(const char *path, int flags, int mode)
{
    return lw_syscall3(LW_NR_OPEN, (long)(uintptr_t)path, flags, mode);
}

static long lw_sys_close(int fd)
{
    return lw_syscall1(LW_NR_CLOSE, fd);
}

static long lw_sys_read(int fd, void *buf, size_t count)
{
    return lw_syscall3(LW_NR_READ, fd, (long)(uintptr_t)buf, (long)count);
}

static long lw_sys_write(int fd, const void *buf, size_t count)
{
    return lw_syscall3(LW_NR_WRITE, fd, (long)(uintptr_t)buf, (long)count);
}

static long lw_sys_writev(int fd, const struct lw_iovec *iov, int iovcnt)
{
    return lw_syscall3(LW_NR_WRITEV, fd, (long)(uintptr_t)iov, iovcnt);
}

static long lw_sys_ioctl(int fd, unsigned long req, void *arg)
{
    return lw_syscall3(LW_NR_IOCTL, fd, (long)req, (long)(uintptr_t)arg);
}

static long lw_sys_fork(void)
{
    return lw_syscall0(LW_NR_FORK);
}

static long lw_sys_dup2(int oldfd, int newfd)
{
    return lw_syscall2(LW_NR_DUP2, oldfd, newfd);
}

static long lw_sys_execve(const char *path, char *const argv[], char *const envp[])
{
    return lw_syscall3(LW_NR_EXECVE, (long)(uintptr_t)path,
                       (long)(uintptr_t)argv, (long)(uintptr_t)envp);
}

static long lw_sys_wait4(int pid, int *status, int options, void *rusage)
{
    return lw_syscall4(LW_NR_WAIT4, pid, (long)(uintptr_t)status, options,
                       (long)(uintptr_t)rusage);
}

static long lw_sys_kill(int pid, int sig)
{
    return lw_syscall2(LW_NR_KILL, pid, sig);
}

static long lw_sys_setuid32(unsigned int uid)
{
    return lw_syscall1(LW_NR_SETUID32, (long)uid);
}

static long lw_sys_setgid32(unsigned int gid)
{
    return lw_syscall1(LW_NR_SETGID32, (long)gid);
}

static long lw_sys_rt_sigaction(int sig, const struct lw_k_sigaction *act,
                                struct lw_k_sigaction *oact)
{
    return lw_syscall4(LW_NR_RT_SIGACTION, sig, (long)(uintptr_t)act,
                       (long)(uintptr_t)oact, 8L);
}

static __attribute__((noreturn)) void lw_sys_exit_group(int code)
{
    lw_syscall1(LW_NR_EXIT_GROUP, code);
    for (;;) {
    }
}

__attribute__((naked)) static void lw_sigreturn(void)
{
    __asm__ volatile(
        "mov r7, #173\n"
        "svc #0\n"
    );
}

static void lw_install_signal(int sig, void (*handler)(int))
{
    struct lw_k_sigaction sa;
    lw_memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handler;
    sa.sa_flags = LW_SA_RESTORER | LW_SA_RESTART;
    sa.sa_restorer = lw_sigreturn;
    lw_sys_rt_sigaction(sig, &sa, NULL);
}

static void lw_buf_append_str(char *buf, size_t cap, size_t *pos, const char *s)
{
    size_t i = *pos;
    if (s == NULL || cap == 0) {
        return;
    }
    while (*s != '\0' && i + 1 < cap) {
        buf[i++] = *s++;
    }
    buf[i] = '\0';
    *pos = i;
}

static void lw_buf_append_int(char *buf, size_t cap, size_t *pos, int val)
{
    size_t i = *pos;
    if (i + 1 >= cap) {
        return;
    }
    i += lw_format_int(&buf[i], cap - i, val);
    *pos = i;
}

static volatile int g_child_pid = -1;
static int g_log_fd_main = -1;
static int g_log_fd_radio = -1;
static int g_log_inited = 0;

static void lw_log_write(int prio, const char *tag, const char *msg)
{
    int fd;
    uint8_t p = (uint8_t)prio;
    struct lw_iovec vec[3];
    long rc;

    if (tag == NULL) {
        tag = "";
    }
    if (msg == NULL) {
        msg = "";
    }

    if (!g_log_inited) {
        g_log_fd_main = (int)lw_sys_open("/dev/log/main", LW_O_WRONLY, 0);
        g_log_fd_radio = (int)lw_sys_open("/dev/log/radio", LW_O_WRONLY, 0);
        g_log_inited = 1;
    }

    fd = lw_is_radio_tag(tag) ? g_log_fd_radio : g_log_fd_main;
    if (fd < 0) {
        return;
    }

    vec[0].iov_base = &p;
    vec[0].iov_len = 1;
    vec[1].iov_base = (void *)(uintptr_t)tag;
    vec[1].iov_len = lw_strlen(tag) + 1;
    vec[2].iov_base = (void *)(uintptr_t)msg;
    vec[2].iov_len = lw_strlen(msg) + 1;

    do {
        rc = lw_sys_writev(fd, vec, 3);
    } while (rc == -LW_EINTR);
}

static void lw_emit_log_line(const char *tag, const char *line, void *ctx)
{
    (void)ctx;
    lw_log_write(LW_LOG_INFO, tag, line);
}

static void lw_write_stderr(const char *msg)
{
    size_t len = lw_strlen(msg);
    size_t off = 0;
    while (off < len) {
        long rc = lw_sys_write(2, msg + off, len - off);
        if (rc == -LW_EINTR) {
            continue;
        }
        if (rc <= 0) {
            break;
        }
        off += (size_t)rc;
    }
}

static __attribute__((noreturn)) void lw_fatal(const char *msg)
{
    lw_write_stderr(msg);
    lw_log_write(LW_LOG_ERROR, "logwrapper", msg);
    lw_sys_exit_group(-1);
}

static __attribute__((noreturn)) void lw_usage(void)
{
    lw_fatal(LW_USAGE_MSG);
}

static void lw_signal_handler(int sig)
{
    int pid = g_child_pid;
    char buf[128];
    size_t pos = 0;

    lw_buf_append_str(buf, sizeof(buf), &pos, "Got signal ");
    lw_buf_append_int(buf, sizeof(buf), &pos, sig);
    lw_buf_append_str(buf, sizeof(buf), &pos, ".\n");
    lw_log_write(LW_LOG_DEBUG, "logwrapper", buf);

    if (pid != -1) {
        pos = 0;
        lw_buf_append_str(buf, sizeof(buf), &pos, "Forwards signal ");
        lw_buf_append_int(buf, sizeof(buf), &pos, sig);
        lw_buf_append_str(buf, sizeof(buf), &pos, " to ");
        lw_buf_append_int(buf, sizeof(buf), &pos, pid);
        lw_buf_append_str(buf, sizeof(buf), &pos, ".\n");
        lw_log_write(LW_LOG_DEBUG, "logwrapper", buf);
        lw_sys_kill(pid, sig);
    }
}

static void lw_parent(const char *tag, int segv, int parent_read)
{
    char buf[LW_BUF_SIZE];
    char msg[512];
    const char *bname;
    size_t sz = 0;
    size_t pos;
    int status = 0xaaaa;
    long wrc;

    bname = lw_basename_ptr(tag);
    if (bname == NULL) {
        bname = tag;
    }

    for (;;) {
        long n = lw_sys_read(parent_read, &buf[sz], (LW_BUF_SIZE - 1) - sz);
        if (n < 1) {
            if (sz != 0) {
                buf[sz] = '\0';
                lw_log_write(LW_LOG_INFO, bname, buf);
            }
            break;
        }
        sz = lw_process_chunk(buf, sz, (size_t)n, bname, lw_emit_log_line, NULL);
    }

    do {
        wrc = lw_sys_wait4(-1, &status, 0, NULL);
    } while (wrc == -LW_EINTR);

    if (wrc < 0) {
        pos = 0;
        lw_buf_append_str(msg, sizeof(msg), &pos, tag);
        lw_buf_append_str(msg, sizeof(msg), &pos, " wait() failed: errno ");
        lw_buf_append_int(msg, sizeof(msg), &pos, (int)(-wrc));
        lw_log_write(LW_LOG_INFO, "logwrapper", msg);
    } else {
        lw_wait_outcome_t out = lw_decode_wait_status(status, segv);
        if (out.kind == LW_WAIT_SIGNALED) {
            pos = 0;
            lw_buf_append_str(msg, sizeof(msg), &pos, tag);
            lw_buf_append_str(msg, sizeof(msg), &pos, " terminated by signal ");
            lw_buf_append_int(msg, sizeof(msg), &pos, out.value);
            lw_log_write(LW_LOG_INFO, "logwrapper", msg);
        } else if (out.kind == LW_WAIT_EXITED_NONZERO) {
            pos = 0;
            lw_buf_append_str(msg, sizeof(msg), &pos, tag);
            lw_buf_append_str(msg, sizeof(msg), &pos, " terminated by exit(");
            lw_buf_append_int(msg, sizeof(msg), &pos, out.value);
            lw_buf_append_str(msg, sizeof(msg), &pos, ")");
            lw_log_write(LW_LOG_INFO, "logwrapper", msg);
            if (out.should_exit) {
                lw_sys_exit_group(out.exit_code);
            }
        } else if (out.kind == LW_WAIT_STOPPED) {
            pos = 0;
            lw_buf_append_str(msg, sizeof(msg), &pos, tag);
            lw_buf_append_str(msg, sizeof(msg), &pos, " stopped by signal ");
            lw_buf_append_int(msg, sizeof(msg), &pos, out.value);
            lw_log_write(LW_LOG_INFO, "logwrapper", msg);
        }
    }

    if (segv) {
        *(volatile int *)(uintptr_t)status = 0;
    }
}

static int lw_has_slash(const char *s)
{
    while (*s != '\0') {
        if (*s == '/') {
            return 1;
        }
        s++;
    }
    return 0;
}

static const char *lw_find_path_env(char *const envp[])
{
    size_t i;
    if (envp == NULL) {
        return NULL;
    }
    for (i = 0; envp[i] != NULL; i++) {
        if (lw_strncmp(envp[i], "PATH=", 5) == 0) {
            return envp[i] + 5;
        }
    }
    return NULL;
}

static long lw_execvp(const char *cmd, char *const child_argv[], char *const envp[])
{
    const char *path_env;
    const char *p;
    char pathbuf[512];
    long rc = -2; /* ENOENT */

    if (cmd == NULL || cmd[0] == '\0') {
        return -2;
    }
    if (lw_has_slash(cmd)) {
        return lw_sys_execve(cmd, child_argv, envp);
    }

    path_env = lw_find_path_env(envp);
    if (path_env == NULL || path_env[0] == '\0') {
        path_env = "/bin:/system/bin:/usr/bin:/sbin";
    }

    p = path_env;
    for (;;) {
        const char *colon = p;
        size_t dir_len;
        while (*colon != '\0' && *colon != ':') {
            colon++;
        }
        dir_len = (size_t)(colon - p);
        if (lw_path_join(pathbuf, sizeof(pathbuf), p, dir_len, cmd) == 0) {
            rc = lw_sys_execve(pathbuf, child_argv, envp);
        }
        if (*colon == '\0') {
            break;
        }
        p = colon + 1;
    }
    return rc;
}

static __attribute__((noreturn)) void lw_child(char **child_argv, char **envp)
{
    char msg[512];
    size_t pos = 0;
    long rc;

    /* argv from kernel is already NULL-terminated at argv[argc]. */
    rc = lw_execvp(child_argv[0], child_argv, envp);
    lw_buf_append_str(msg, sizeof(msg), &pos, "executing ");
    lw_buf_append_str(msg, sizeof(msg), &pos, child_argv[0]);
    lw_buf_append_str(msg, sizeof(msg), &pos, " failed: errno ");
    lw_buf_append_int(msg, sizeof(msg), &pos, (int)(-rc));
    lw_buf_append_str(msg, sizeof(msg), &pos, "\n");
    lw_log_write(LW_LOG_ERROR, "logwrapper", msg);
    lw_sys_exit_group(-1);
}

int lw_main(int argc, char **argv, char **envp);

__attribute__((used)) int lw_main(int argc, char **argv, char **envp)
{
    lw_args_t args;
    int ptty;
    int child_ptty;
    int zero = 0;
    unsigned int ptn = 0;
    char pts[32];
    long pid;

    if (lw_parse_args(argc, argv, &args) != 0) {
        lw_usage();
    }

    ptty = (int)lw_sys_open("/dev/ptmx", LW_O_RDWR, 0);
    if (ptty <= -1) {
        lw_fatal("Cannot create parent ptty\n");
    }
    if (lw_sys_ioctl(ptty, LW_TIOCSPTLCK, &zero) < 0 ||
        lw_sys_ioctl(ptty, LW_TIOCGPTN, &ptn) < 0 ||
        lw_format_pts_path(pts, sizeof(pts), ptn) != 0) {
        lw_fatal("Problem with /dev/ptmx\n");
    }

    pid = lw_sys_fork();
    if (pid <= -1) {
        lw_fatal("Failed to fork\n");
    }

    if (pid == 0) {
        child_ptty = (int)lw_sys_open(pts, LW_O_RDWR, 0);
        if (child_ptty <= -1) {
            lw_fatal("Problem with child ptty\n");
        }
        lw_sys_close(ptty);
        lw_sys_dup2(child_ptty, 1);
        lw_sys_dup2(child_ptty, 2);
        lw_sys_close(child_ptty);
        lw_child(args.child_argv, envp);
    } else {
        lw_sys_setgid32(LW_AID_LOG);
        lw_sys_setuid32(LW_AID_LOG);
        g_child_pid = (int)pid;
        lw_install_signal(LW_SIGHUP, lw_signal_handler);
        lw_install_signal(LW_SIGTERM, lw_signal_handler);
        lw_install_signal(LW_SIGINT, lw_signal_handler);
        lw_parent(args.child_argv[0], args.segv, ptty);
    }

    return 0;
}

__attribute__((naked, used)) void _start(void)
{
    __asm__ volatile(
        "ldr r0, [sp]\n"
        "add r1, sp, #4\n"
        "add r2, r0, #1\n"
        "add r2, r1, r2, lsl #2\n"
        "mov r3, sp\n"
        "bic r3, r3, #7\n"
        "mov sp, r3\n"
        "bl lw_main\n"
        "mov r7, #248\n"
        "svc #0\n"
    );
}

#endif /* LOGWRAPPER_HOST_TEST */
