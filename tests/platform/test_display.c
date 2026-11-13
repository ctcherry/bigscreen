/* The display library's pure parts (src/display/): the marker's format and
 * files, what restoring finds with no compositor to ask, and picking an
 * output's mode for a rate. No compositor is needed: the live Wayland side
 * is tested against a fake compositor in test_display_wayland.c. */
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

/* ---- Picking a mode ------------------------------------------------------------- */

static const bs_display_mode_info linuxbox[] = {
    {3840, 2160, 60000, true, false},  {3840, 2160, 59940, false, false}, {3840, 2160, 50000, false, false},
    {3840, 2160, 30000, false, false}, {3840, 2160, 29970, false, false}, {3840, 2160, 25000, false, false},
    {3840, 2160, 24000, false, false}, {3840, 2160, 23976, false, false}, {1920, 1080, 60000, false, false},
    {1920, 1080, 23976, false, false},
};
#define N (sizeof linuxbox / sizeof linuxbox[0])

static void test_the_mode_for_each_rate_at_the_same_size(void)
{
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 23976), 7);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 23976024 / 1000), 7);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 24000), 6);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 25000), 5);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 29970), 4);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 50000), 2);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 59940), 1);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 3840, 2160, 60000), 0);
    CHECK_INT(bs_display_pick_mode(linuxbox, N, 1920, 1080, 23976), 9);
}

static void test_the_nearest_mode_within_half_a_percent(void)
{
    /* KWin's rounding: 23.98 and 59.94 often arrive as 23976/59940, but a
     * panel's 59.997 is near enough to 60. */
    const bs_display_mode_info panel[] = {{3840, 2160, 59997, true, false}, {1920, 1080, 59963, false, false}};
    CHECK_INT(bs_display_pick_mode(panel, 2, 3840, 2160, 60000), 0);
    CHECK_INT(bs_display_pick_mode(panel, 2, 3840, 2160, 23976), -1); /* no film mode */
    CHECK_INT(bs_display_pick_mode(panel, 2, 2560, 1440, 60000), -1); /* no such size */
    const bs_display_mode_info no_film[] = {{3840, 2160, 60000, true, false},
                                            {3840, 2160, 24000, false, false}};
    CHECK_INT(bs_display_pick_mode(no_film, 2, 3840, 2160, 23976), 1); /* 0.1% off: still better than 60 */
    CHECK_INT(bs_display_pick_mode(no_film, 2, 3840, 2160, 25000), -1);
    const bs_display_mode_info variable[] = {{3840, 2160, 0, false, false}};
    CHECK_INT(bs_display_pick_mode(variable, 1, 3840, 2160, 60000), -1);
}

/* DC-9: 1080i50 and 1080p50 (or 1080p at 49.95) have one size and nearly
 * one rate; the progressive one is taken, nearer or not. */
static void test_a_progressive_mode_wins_over_an_interlaced_one_at_any_distance(void)
{
    const bs_display_mode_info modes[] = {{1920, 1080, 50000, false, true}, {1920, 1080, 49950, false, false}};
    CHECK_INT(bs_display_pick_mode(modes, 2, 1920, 1080, 50000), 1);
    const bs_display_mode_info preferred_interlaced[] = {{1920, 1080, 50000, true, true},
                                                         {1920, 1080, 50000, false, false}};
    CHECK_INT(bs_display_pick_mode(preferred_interlaced, 2, 1920, 1080, 50000), 1);
    /* Among progressive modes the rule is as before: the nearest. */
    const bs_display_mode_info three[] = {
        {1920, 1080, 50000, false, true}, {1920, 1080, 49950, false, false}, {1920, 1080, 50000, false, false}};
    CHECK_INT(bs_display_pick_mode(three, 3, 1920, 1080, 50000), 2);
}

static void test_an_interlaced_mode_is_taken_when_it_is_the_only_one(void)
{
    const bs_display_mode_info modes[] = {{1920, 1080, 60000, true, false}, {1920, 1080, 50000, false, true}};
    CHECK_INT(bs_display_pick_mode(modes, 2, 1920, 1080, 50000), 1);
    /* A progressive mode more than 0.5% off doesn't count. */
    const bs_display_mode_info far[] = {{1920, 1080, 50000, false, true}, {1920, 1080, 49000, false, false}};
    CHECK_INT(bs_display_pick_mode(far, 2, 1920, 1080, 50000), 0);
}

int main(void)
{
    RUN(test_the_marker_lives_in_the_cache_dir);
    RUN(test_the_marker_round_trips_as_key_value_lines);
    RUN(test_a_marker_parse_ignores_comments_unknown_keys_and_crlf);
    RUN(test_an_old_format_marker_still_parses);
    RUN(test_a_broken_marker_is_rejected);
    RUN(test_writing_reading_and_removing_the_marker_file);
    RUN(test_restoring_with_no_marker_does_nothing);
    RUN(test_an_unreadable_marker_is_deleted);
    RUN(test_a_marker_with_nowhere_to_restore_stays);
    RUN(test_the_mode_for_each_rate_at_the_same_size);
    RUN(test_the_nearest_mode_within_half_a_percent);
    RUN(test_a_progressive_mode_wins_over_an_interlaced_one_at_any_distance);
    RUN(test_an_interlaced_mode_is_taken_when_it_is_the_only_one);
    return test_report();
}
