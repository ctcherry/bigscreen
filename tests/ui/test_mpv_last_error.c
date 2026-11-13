/* The end-file's detail (src/ui/mpv_last_error.c, the code review's
 * PB-4): only an error-level line from the final few seconds, never a
 * warning, never an old error. Driven with a fake clock. */
#include "../test.h"
#include "ui/mpv_last_error.h"

#include <string.h>

#define S 1000000000LL /* one second in ns */

static void feed(bs_mpv_last_error *le, bs_mpv_line_level level, const char *prefix, const char *text, int64_t at)
{
    bs_mpv_last_error_feed(le, level, prefix, text, strlen(text), at);
}

static void test_a_recent_error_is_the_detail(void)
{
    bs_mpv_last_error le;
    bs_mpv_last_error_reset(&le);
    CHECK(bs_mpv_last_error_detail(&le, 0) == NULL);
    feed(&le, BS_MPV_LINE_ERROR, "ffmpeg", "Input/output error", 100 * S);
    CHECK_STR(bs_mpv_last_error_detail(&le, 100 * S), "[ffmpeg] Input/output error");
    CHECK_STR(bs_mpv_last_error_detail(&le, 100 * S + BS_MPV_LAST_ERROR_WINDOW_NS), "[ffmpeg] Input/output error");
}

/* The MKV's index warning at the start, a share drop forty minutes later
 * with nothing at error level: no detail. */
static void test_a_warning_is_never_the_detail(void)
{
    bs_mpv_last_error le;
    bs_mpv_last_error_reset(&le);
    feed(&le, BS_MPV_LINE_WARN, "mkv", "Discarding potentially broken or useless index.", 1 * S);
    CHECK(bs_mpv_last_error_detail(&le, 2400 * S) == NULL);
    /* Not even a moment later. */
    CHECK(bs_mpv_last_error_detail(&le, 1 * S) == NULL);
    CHECK_STR(bs_mpv_last_error_warning(&le), "[mkv] Discarding potentially broken or useless index.");
}

/* An error mpv got past long ago isn't attached to the end. */
static void test_an_old_error_is_not_the_detail(void)
{
    bs_mpv_last_error le;
    bs_mpv_last_error_reset(&le);
    feed(&le, BS_MPV_LINE_ERROR, "ffmpeg/video", "h264: error while decoding MB 61 21", 60 * S);
    CHECK(bs_mpv_last_error_detail(&le, 60 * S + BS_MPV_LAST_ERROR_WINDOW_NS + 1) == NULL);
    CHECK(bs_mpv_last_error_detail(&le, 3600 * S) == NULL);
}

/* A warning after an error doesn't hide it, and the latest error wins. */
static void test_levels_are_kept_apart(void)
{
    bs_mpv_last_error le;
    bs_mpv_last_error_reset(&le);
    feed(&le, BS_MPV_LINE_ERROR, "ffmpeg", "first", 10 * S);
    feed(&le, BS_MPV_LINE_ERROR, "ffmpeg", "Input/output error", 11 * S);
    feed(&le, BS_MPV_LINE_WARN, "demux", "Too many packets in the demuxer packet queues:", 12 * S);
    feed(&le, BS_MPV_LINE_OTHER, "cplayer", "info line", 12 * S);
    CHECK_STR(bs_mpv_last_error_detail(&le, 13 * S), "[ffmpeg] Input/output error");
    CHECK_STR(bs_mpv_last_error_warning(&le), "[demux] Too many packets in the demuxer packet queues:");
    feed(&le, BS_MPV_LINE_ERROR, "ffmpeg", "", 13 * S); /* empty: ignored */
    CHECK_STR(bs_mpv_last_error_detail(&le, 13 * S), "[ffmpeg] Input/output error");
    bs_mpv_last_error_reset(&le);
    CHECK(bs_mpv_last_error_detail(&le, 13 * S) == NULL);
    CHECK(bs_mpv_last_error_warning(&le) == NULL);
}

int main(void)
{
    RUN(test_a_recent_error_is_the_detail);
    RUN(test_a_warning_is_never_the_detail);
    RUN(test_an_old_error_is_not_the_detail);
    RUN(test_levels_are_kept_apart);
    return test_report();
}
