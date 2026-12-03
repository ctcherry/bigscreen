/* The display library's pure parts (src/display/): the marker's format and
 * files, and what restoring finds with no compositor to ask (picking a mode
 * for a rate is test_display_mode_rules', on every OS). No compositor is
 * needed: the live Wayland side is tested against a fake compositor in
 * test_display_wayland.c. */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../test.h"
#include "display/backstop.h"
#include "display/display.h"
#include "display/marker.h"

static char *temp_dir(void)
{
    char tmpl[] = "/tmp/bs-display-XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    return strdup(dir);
}

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    fputs(text, f);
    fclose(f);
}

static int count_entries(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)))
        n += strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
    closedir(d);
    return n;
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* ---- The marker -------------------------------------------------------------- */

static void test_the_marker_lives_in_the_cache_dir(void)
{
    char *path = bs_display_marker_path("/home/u/.cache/bigscreen");
    CHECK_STR(path, "/home/u/.cache/bigscreen/display-mode");
    free(path);
}

static void test_the_marker_round_trips_as_key_value_lines(void)
{
    bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000};
    char *text = bs_display_marker_format(&m);
    CHECK_CONTAINS(text, "version=1\n");
    CHECK_CONTAINS(text, "display=HDMI-A-2\n");
    CHECK_NOT_CONTAINS(text, "output=");
    CHECK_CONTAINS(text, "width=3840\n");
    CHECK_CONTAINS(text, "height=2160\n");
    CHECK_CONTAINS(text, "refresh_mhz=60000\n");
    bs_display_marker back;
    CHECK_INT(bs_display_marker_parse(text, &back), 0);
    CHECK_STR(back.display, "HDMI-A-2");
    CHECK_INT(back.width, 3840);
    CHECK_INT(back.height, 2160);
    CHECK_INT(back.refresh_mhz, 60000);
    free(text);
}

/* HDR output's ticket 03: hdr= and wcg= lines only when recorded. */
static void test_a_marker_records_hdr_and_wcg_only_when_set(void)
{
    bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000,
                           .hdr = BS_DISPLAY_FLAG_OFF, .wcg = BS_DISPLAY_FLAG_ON};
    char *text = bs_display_marker_format(&m);
    CHECK_CONTAINS(text, "hdr=off\n");
    CHECK_CONTAINS(text, "wcg=on\n");
    bs_display_marker back;
    CHECK_INT(bs_display_marker_parse(text, &back), 0);
    CHECK_INT(back.hdr, BS_DISPLAY_FLAG_OFF);
    CHECK_INT(back.wcg, BS_DISPLAY_FLAG_ON);
    free(text);
    m.hdr = m.wcg = BS_DISPLAY_FLAG_KEEP;
    text = bs_display_marker_format(&m);
    CHECK_NOT_CONTAINS(text, "hdr=");
    CHECK_NOT_CONTAINS(text, "wcg=");
    CHECK_INT(bs_display_marker_parse(text, &back), 0);
    CHECK_INT(back.hdr, BS_DISPLAY_FLAG_KEEP);
    free(text);
    /* Something else in a line: leave it. */
    CHECK_INT(bs_display_marker_parse("version=1\nwidth=1\nheight=1\nrefresh_mhz=1\nhdr=maybe\n", &back), 0);
    CHECK_INT(back.hdr, BS_DISPLAY_FLAG_KEEP);
}

static void test_a_marker_parse_ignores_comments_unknown_keys_and_crlf(void)
{
    bs_display_marker m;
    CHECK_INT(bs_display_marker_parse("# hi\r\nversion=1\r\nfuture=x\r\nwidth=1920\r\nheight=1080\r\nrefresh_mhz=59940\r\n",
                                      &m),
              0);
    CHECK_STR(m.display, ""); /* the default output */
    CHECK_INT(m.refresh_mhz, 59940);
}

/* Markers from before `display=`: the Display's name came as `output=`, or
 * not at all (the default Display). */
static void test_an_old_format_marker_still_parses(void)
{
    bs_display_marker m;
    CHECK_INT(bs_display_marker_parse("# bigscreen: the display mode to put back (ADR 0006)\nversion=1\n"
                                      "output=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n",
                                      &m),
              0);
    CHECK_STR(m.display, "HDMI-A-2");
    CHECK_INT(m.refresh_mhz, 60000);
    CHECK_INT(bs_display_marker_parse("version=1\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n", &m), 0);
    CHECK_STR(m.display, "");
    /* `display` wins over `output`, in either order. */
    CHECK_INT(bs_display_marker_parse("version=1\ndisplay=KYREL-AVR\noutput=HDMI-A-2\nwidth=1920\nheight=1080\n"
                                      "refresh_mhz=60000\n",
                                      &m),
              0);
    CHECK_STR(m.display, "KYREL-AVR");
    CHECK_INT(bs_display_marker_parse("version=1\noutput=HDMI-A-2\ndisplay=KYREL-AVR\nwidth=1920\nheight=1080\n"
                                      "refresh_mhz=60000\n",
                                      &m),
              0);
    CHECK_STR(m.display, "KYREL-AVR");
}

/* Codex PX-3: where the Display's id isn't its name (Windows' device), a
 * `device=` line carries it; a marker without one (Linux, or written
 * before) reads with an empty device. */
static void test_a_marker_carries_the_device_where_the_name_is_not_the_id(void)
{
    bs_display_marker m = {.display = "SONY TV", .device = "\\\\.\\DISPLAY2", .width = 3840, .height = 2160,
                           .refresh_mhz = 60000};
    char *text = bs_display_marker_format(&m);
    CHECK_CONTAINS(text, "display=SONY TV\ndevice=\\\\.\\DISPLAY2\n");
    bs_display_marker back;
    CHECK_INT(bs_display_marker_parse(text, &back), 0);
    CHECK_STR(back.display, "SONY TV");
    CHECK_STR(back.device, "\\\\.\\DISPLAY2");
    free(text);
    m = (bs_display_marker){.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000};
    text = bs_display_marker_format(&m);
    CHECK_NOT_CONTAINS(text, "device=");
    free(text);
    CHECK_INT(bs_display_marker_parse("version=1\ndisplay=SONY TV\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n",
                                      &back),
              0);
    CHECK_STR(back.device, "");
}

static void test_a_broken_marker_is_rejected(void)
{
    bs_display_marker m;
    CHECK_INT(bs_display_marker_parse("", &m), EINVAL);
    CHECK_INT(bs_display_marker_parse("version=2\nwidth=1\nheight=1\nrefresh_mhz=1\n", &m), EINVAL);
    CHECK_INT(bs_display_marker_parse("version=1\nwidth=3840\nheight=2160\n", &m), EINVAL); /* no rate */
    CHECK_INT(bs_display_marker_parse("version=1\nwidth=3840\nheight=x\nrefresh_mhz=60000\n", &m), EINVAL);
    CHECK_INT(bs_display_marker_parse("version=1\nwidth=0\nheight=2160\nrefresh_mhz=60000\n", &m), EINVAL);
    CHECK_INT(bs_display_marker_parse("garbage\n", &m), EINVAL);
}

static void test_writing_reading_and_removing_the_marker_file(void)
{
    char *dir = temp_dir();
    char *path = bs_display_marker_path(dir);
    bs_display_marker m;
    CHECK_INT(bs_display_marker_read(path, &m), ENOENT);
    bs_display_marker w = {.display = "DP-1", .width = 2560, .height = 1440, .refresh_mhz = 143998};
    CHECK_INT(bs_display_marker_write(path, &w), 0);
    CHECK_INT(bs_display_marker_read(path, &m), 0);
    CHECK_STR(m.display, "DP-1");
    CHECK_INT(m.refresh_mhz, 143998);
    /* Atomically: no temp file left beside it. */
    CHECK_INT(count_entries(dir), 1);
    /* Overwriting replaces it whole. */
    w.refresh_mhz = 60000;
    CHECK_INT(bs_display_marker_write(path, &w), 0);
    CHECK_INT(bs_display_marker_read(path, &m), 0);
    CHECK_INT(m.refresh_mhz, 60000);
    CHECK_INT(bs_display_marker_remove(path), 0);
    CHECK(!exists(path));
    CHECK_INT(bs_display_marker_remove(path), 0); /* already gone is fine */
    /* A folder that isn't there is an error, not a crash. */
    char *nowhere = bs_display_marker_path("/nonexistent-bigscreen-dir");
    CHECK_INT(bs_display_marker_write(nowhere, &w), ENOENT);
    free(nowhere);
    rmdir(dir);
    free(path);
    free(dir);
}

static void test_restoring_with_no_marker_does_nothing(void)
{
    char *dir = temp_dir();
    char *path = bs_display_marker_path(dir);
    char detail[256];
    CHECK_INT(bs_display_restore_marker(NULL, NULL, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_NONE);
    rmdir(dir);
    free(path);
    free(dir);
}

static void test_an_unreadable_marker_is_deleted(void)
{
    char *dir = temp_dir();
    char *path = bs_display_marker_path(dir);
    write_text(path, "not a marker\n");
    char detail[256];
    CHECK_INT(bs_display_restore_marker(NULL, NULL, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_INVALID);
    CHECK(!exists(path));
    rmdir(dir);
    free(path);
    free(dir);
}

static void test_a_marker_with_nowhere_to_restore_stays(void)
{
    char *dir = temp_dir();
    char *path = bs_display_marker_path(dir);
    bs_display_marker w = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000};
    CHECK_INT(bs_display_marker_write(path, &w), 0);
    char detail[256];
    CHECK_INT(bs_display_restore_marker(NULL, NULL, path, 100, detail, sizeof detail), BS_DISPLAY_RESTORE_FAILED);
    CHECK_CONTAINS(detail, "HDMI-A-2");
    CHECK(exists(path)); /* for the next start, or the supervisor */
    unlink(path);
    rmdir(dir);
    free(path);
    free(dir);
}

int main(void)
{
    RUN(test_the_marker_lives_in_the_cache_dir);
    RUN(test_the_marker_round_trips_as_key_value_lines);
    RUN(test_a_marker_records_hdr_and_wcg_only_when_set);
    RUN(test_a_marker_parse_ignores_comments_unknown_keys_and_crlf);
    RUN(test_an_old_format_marker_still_parses);
    RUN(test_a_marker_carries_the_device_where_the_name_is_not_the_id);
    RUN(test_a_broken_marker_is_rejected);
    RUN(test_writing_reading_and_removing_the_marker_file);
    RUN(test_restoring_with_no_marker_does_nothing);
    RUN(test_an_unreadable_marker_is_deleted);
    RUN(test_a_marker_with_nowhere_to_restore_stays);
    return test_report();
}
