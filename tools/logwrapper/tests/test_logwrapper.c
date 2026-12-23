#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../logwrapper.c"

typedef struct test_log_capture {
    int count;
    char tags[16][64];
    char lines[16][LW_BUF_SIZE];
} test_log_capture_t;

static void capture_cb(const char *tag, const char *line, void *ctx)
{
    test_log_capture_t *cap = (test_log_capture_t *)ctx;
    if (cap->count < 16) {
        snprintf(cap->tags[cap->count], sizeof(cap->tags[0]), "%s",
                 tag ? tag : "");
        snprintf(cap->lines[cap->count], sizeof(cap->lines[0]), "%s",
                 line ? line : "");
        cap->count++;
    }
}

static void test_cli_parsing(void)
{
    lw_args_t out;
    char *argv_empty[] = { "logwrapper", NULL };
    char *argv_d_only[] = { "logwrapper", "-d", NULL };
    char *argv_normal[] = { "logwrapper", "/system/bin/hagodaemon", "arg1", "arg2", NULL };
    char *argv_d_cmd[] = { "logwrapper", "-d", "/bin/sh", "-c", "echo hi", NULL };

    assert(lw_parse_args(1, argv_empty, &out) == -1);
    assert(lw_parse_args(2, argv_d_only, &out) == -1);

    assert(lw_parse_args(4, argv_normal, &out) == 0);
    assert(out.segv == 0);
    assert(out.child_argc == 3);
    assert(strcmp(out.child_argv[0], "/system/bin/hagodaemon") == 0);
    assert(strcmp(out.child_argv[1], "arg1") == 0);
    assert(strcmp(out.child_argv[2], "arg2") == 0);

    assert(lw_parse_args(5, argv_d_cmd, &out) == 0);
    assert(out.segv == 1);
    assert(out.child_argc == 3);
    assert(strcmp(out.child_argv[0], "/bin/sh") == 0);
    assert(strcmp(out.child_argv[1], "-c") == 0);
    assert(strcmp(out.child_argv[2], "echo hi") == 0);
}

static void test_basename_and_radio_tags(void)
{
    assert(strcmp(lw_basename_ptr("/system/vendor/sony/bin/hagodaemon"), "hagodaemon") == 0);
    assert(strcmp(lw_basename_ptr("hagodaemon"), "hagodaemon") == 0);
    assert(strcmp(lw_basename_ptr("/bin/sh"), "sh") == 0);

    assert(lw_is_radio_tag("RIL") == 1);
    assert(lw_is_radio_tag("RIL_DAEMON") == 1);
    assert(lw_is_radio_tag("HTC_RIL") == 1);
    assert(lw_is_radio_tag("CDMA") == 1);
    assert(lw_is_radio_tag("PHONE") == 1);
    assert(lw_is_radio_tag("AT") == 1);
    assert(lw_is_radio_tag("GSM") == 1);
    assert(lw_is_radio_tag("STK") == 1);
    assert(lw_is_radio_tag("SMS") == 1);

    assert(lw_is_radio_tag("hagodaemon") == 0);
    assert(lw_is_radio_tag("wpa_supplicant") == 0);
    assert(lw_is_radio_tag("logwrapper") == 0);
    assert(lw_is_radio_tag(NULL) == 0);
}

static void test_line_forwarding_and_cr_strip(void)
{
    char buf[LW_BUF_SIZE];
    test_log_capture_t cap;
    size_t sz = 0;

    memset(&cap, 0, sizeof(cap));

    memcpy(buf, "hello\r\nworld\npart", 17);
    sz = lw_process_chunk(buf, sz, 17, "hagodaemon", capture_cb, &cap);
    assert(cap.count == 2);
    assert(strcmp(cap.tags[0], "hagodaemon") == 0);
    assert(strcmp(cap.lines[0], "hello") == 0);
    assert(strcmp(cap.lines[1], "world") == 0);
    assert(sz == 4);
    assert(memcmp(buf, "part", 4) == 0);

    memcpy(&buf[sz], "ial line\n", 9);
    sz = lw_process_chunk(buf, sz, 9, "hagodaemon", capture_cb, &cap);
    assert(cap.count == 3);
    assert(strcmp(cap.lines[2], "partial line") == 0);
    assert(sz == 0);
}

static void test_long_line_flush(void)
{
    char buf[LW_BUF_SIZE];
    test_log_capture_t cap;
    size_t sz;

    memset(&cap, 0, sizeof(cap));
    memset(buf, 'A', LW_BUF_SIZE - 1);

    sz = lw_process_chunk(buf, 0, LW_BUF_SIZE - 1, "hagodaemon", capture_cb, &cap);
    assert(sz == 0);
    assert(cap.count == 1);
    assert(strlen(cap.lines[0]) == LW_BUF_SIZE - 1);
    assert(cap.lines[0][0] == 'A');
    assert(cap.lines[0][LW_BUF_SIZE - 2] == 'A');
}

static void test_exit_status_propagation(void)
{
    lw_wait_outcome_t o;

    o = lw_decode_wait_status(0x0000, 0);
    assert(o.kind == LW_WAIT_EXITED_ZERO && o.should_exit == 0 && o.should_segv == 0);

    o = lw_decode_wait_status(42 << 8, 0);
    assert(o.kind == LW_WAIT_EXITED_NONZERO && o.value == 42);
    assert(o.should_exit == 1 && o.exit_code == 42 && o.should_segv == 0);

    o = lw_decode_wait_status(7 << 8, 1);
    assert(o.kind == LW_WAIT_EXITED_NONZERO && o.value == 7);
    assert(o.should_exit == 0 && o.should_segv == 1);

    o = lw_decode_wait_status(15, 0); /* SIGTERM */
    assert(o.kind == LW_WAIT_SIGNALED && o.value == 15 && o.should_exit == 0);

    o = lw_decode_wait_status((19 << 8) | 0x7f, 0); /* SIGSTOP */
    assert(o.kind == LW_WAIT_STOPPED && o.value == 19 && o.should_exit == 0);
}

static void test_format_and_path_helpers(void)
{
    char buf[64];
    char tiny[8];

    assert(lw_format_int(buf, sizeof(buf), 0) == 1 && strcmp(buf, "0") == 0);
    assert(lw_format_int(buf, sizeof(buf), 42) == 2 && strcmp(buf, "42") == 0);
    assert(lw_format_int(buf, sizeof(buf), -15) == 3 && strcmp(buf, "-15") == 0);
    assert(lw_format_int(buf, sizeof(buf), -2147483647 - 1) == 11 &&
           strcmp(buf, "-2147483648") == 0);
    assert(lw_format_int(tiny, 3, 12345) == 2 && strcmp(tiny, "12") == 0);

    assert(lw_format_pts_path(buf, sizeof(buf), 0U) == 0 &&
           strcmp(buf, "/dev/pts/0") == 0);
    assert(lw_format_pts_path(buf, sizeof(buf), 123U) == 0 &&
           strcmp(buf, "/dev/pts/123") == 0);
    assert(lw_format_pts_path(tiny, sizeof(tiny), 0U) == -1);
    assert(lw_format_pts_path(buf, 10, 0U) == -1);
    assert(lw_format_pts_path(buf, 11, 0U) == 0 &&
           strcmp(buf, "/dev/pts/0") == 0);

    assert(lw_path_join(buf, sizeof(buf), "/system/bin", 11, "sh") == 0 &&
           strcmp(buf, "/system/bin/sh") == 0);
    assert(lw_path_join(buf, sizeof(buf), "/bin/", 5, "ls") == 0 &&
           strcmp(buf, "/bin/ls") == 0);
    assert(lw_path_join(buf, sizeof(buf), "", 0, "app") == 0 &&
           strcmp(buf, "./app") == 0);
    assert(lw_path_join(tiny, sizeof(tiny), "/system/bin", 11, "sh") == -1);
    assert(lw_path_join(buf, sizeof(buf), "/bin", 4, "") == -1);
}

int main(void)
{
    test_cli_parsing();
    test_basename_and_radio_tags();
    test_line_forwarding_and_cr_strip();
    test_long_line_flush();
    test_exit_status_propagation();
    test_format_and_path_helpers();
    printf("All logwrapper host tests PASSED.\n");
    return 0;
}
