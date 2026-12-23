/*
 * Minimal pure-C99 drop-in replacement for Sony /bin/logwrapper (NW-A40/A50).
 * Links ONLY libc.so.6 (GLIBC_2.4 max) to eliminate ~900 KB/process RSS
 * overhead from unused C++/pthread/glibc_bridge/BIND_NOW dependencies.
 */

#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LOGWRAPPER_HOST_TEST
#include <libgen.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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
    if (argv[1] != NULL && strncmp(argv[1], "-d", 2) == 0) {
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
    if (strcmp(tag, "HTC_RIL") == 0 ||
        strncmp(tag, "RIL", 3) == 0 ||
        strcmp(tag, "AT") == 0 ||
        strcmp(tag, "GSM") == 0 ||
        strcmp(tag, "STK") == 0 ||
        strcmp(tag, "CDMA") == 0 ||
        strcmp(tag, "PHONE") == 0 ||
        strcmp(tag, "SMS") == 0) {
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

    memset(&res, 0, sizeof(res));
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
        memmove(buf, &buf[a], rem);
        return rem;
    }
    return total;
}

#ifndef LOGWRAPPER_HOST_TEST

static volatile sig_atomic_t g_child_pid = -1;
static int g_log_fd_main = -1;
static int g_log_fd_radio = -1;
static int g_log_inited = 0;

static void lw_log_write(int prio, const char *tag, const char *msg)
{
    int fd;
    uint8_t p = (uint8_t)prio;
    struct iovec vec[3];
    ssize_t rc;

    if (tag == NULL) {
        tag = "";
    }
    if (msg == NULL) {
        msg = "";
    }

    if (!g_log_inited) {
        g_log_fd_main = open("/dev/log/main", O_WRONLY);
        g_log_fd_radio = open("/dev/log/radio", O_WRONLY);
        g_log_inited = 1;
    }

    fd = lw_is_radio_tag(tag) ? g_log_fd_radio : g_log_fd_main;
    if (fd < 0) {
        return;
    }

    vec[0].iov_base = &p;
    vec[0].iov_len = 1;
    vec[1].iov_base = (void *)(uintptr_t)tag;
    vec[1].iov_len = strlen(tag) + 1;
    vec[2].iov_base = (void *)(uintptr_t)msg;
    vec[2].iov_len = strlen(msg) + 1;

    do {
        rc = writev(fd, vec, 3);
    } while (rc < 0 && errno == EINTR);
}

static void lw_log_print(int prio, const char *tag, const char *fmt, ...)
{
    char buf[LW_BUF_SIZE];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    lw_log_write(prio, tag, buf);
}

static void lw_emit_log_line(const char *tag, const char *line, void *ctx)
{
    (void)ctx;
    lw_log_print(LW_LOG_INFO, tag, "%s", line);
}

static void lw_fatal(const char *msg)
{
    fputs(msg, stderr);
    lw_log_print(LW_LOG_ERROR, "logwrapper", "%s", msg);
    exit(-1);
}

static void lw_usage(void)
{
    lw_fatal(LW_USAGE_MSG);
}

static void lw_signal_handler(int sig)
{
    pid_t pid = (pid_t)g_child_pid;

    lw_log_print(LW_LOG_DEBUG, "logwrapper", "Got signal %d.\n", sig);
    if (pid != -1) {
        lw_log_print(LW_LOG_DEBUG, "logwrapper", "Forwards signal %d to %d.\n",
                     sig, (int)pid);
        kill(pid, sig);
    }
}

static void lw_parent(const char *tag, int segv, int parent_read)
{
    char buf[LW_BUF_SIZE];
    char *tag_copy = NULL;
    const char *bname;
    size_t sz = 0;
    int status = 0xaaaa;

    /* Preserve __xpg_basename behavior without mutating argv[1]. */
    bname = lw_basename_ptr(tag);
    if (bname == NULL) {
        bname = tag;
    }
    (void)tag_copy;

    for (;;) {
        ssize_t n = read(parent_read, &buf[sz], (LW_BUF_SIZE - 1) - sz);
        if (n < 1) {
            if (sz != 0) {
                buf[sz] = '\0';
                lw_log_print(LW_LOG_INFO, bname, "%s", buf);
            }
            break;
        }
        sz = lw_process_chunk(buf, sz, (size_t)n, bname, lw_emit_log_line, NULL);
    }

    if (wait(&status) == -1) {
        lw_log_print(LW_LOG_INFO, "logwrapper", "%s wait() failed: %s (%d)",
                     tag, strerror(errno), errno);
    } else {
        lw_wait_outcome_t out = lw_decode_wait_status(status, segv);
        if (out.kind == LW_WAIT_SIGNALED) {
            lw_log_print(LW_LOG_INFO, "logwrapper", "%s terminated by signal %d",
                         tag, out.value);
        } else if (out.kind == LW_WAIT_EXITED_NONZERO) {
            lw_log_print(LW_LOG_INFO, "logwrapper", "%s terminated by exit(%d)",
                         tag, out.value);
            if (out.should_exit) {
                exit(out.exit_code);
            }
        } else if (out.kind == LW_WAIT_STOPPED) {
            lw_log_print(LW_LOG_INFO, "logwrapper", "%s stopped by signal %d",
                         tag, out.value);
        }
    }

    if (segv) {
        *(volatile int *)(uintptr_t)status = 0;
    }
}

static void lw_child(int argc, char **argv)
{
    char **c_argv = (char **)malloc(((size_t)argc + 1U) * sizeof(char *));
    if (c_argv == NULL) {
        lw_fatal("Out of memory\n");
    }
    memcpy(c_argv, argv, (size_t)argc * sizeof(char *));
    c_argv[argc] = NULL;

    execvp(c_argv[0], c_argv);
    lw_log_print(LW_LOG_ERROR, "logwrapper", "executing %s failed: %s\n",
                 c_argv[0], strerror(errno));
    free(c_argv);
    exit(-1);
}

int main(int argc, char **argv)
{
    lw_args_t args;
    int ptty;
    int child_ptty;
    char *pts;
    pid_t pid;

    if (lw_parse_args(argc, argv, &args) != 0) {
        lw_usage();
    }

    ptty = open("/dev/ptmx", O_RDWR);
    if (ptty <= -1) {
        lw_fatal("Cannot create parent ptty\n");
    }
    if (grantpt(ptty) != 0 || unlockpt(ptty) != 0 ||
        (pts = ptsname(ptty)) == NULL) {
        lw_fatal("Problem with /dev/ptmx\n");
    }

    pid = fork();
    if (pid <= -1) {
        lw_fatal("Failed to fork\n");
    }

    if (pid == 0) {
        child_ptty = open(pts, O_RDWR);
        if (child_ptty <= -1) {
            lw_fatal("Problem with child ptty\n");
        }
        close(ptty);
        dup2(child_ptty, 1);
        dup2(child_ptty, 2);
        close(child_ptty);
        lw_child(args.child_argc, args.child_argv);
    } else {
        setgid(LW_AID_LOG);
        setuid(LW_AID_LOG);
        g_child_pid = (sig_atomic_t)pid;
        signal(SIGHUP, lw_signal_handler);
        signal(SIGTERM, lw_signal_handler);
        signal(SIGINT, lw_signal_handler);
        lw_parent(args.child_argv[0], args.segv, ptty);
    }

    return 0;
}

#endif /* LOGWRAPPER_HOST_TEST */
