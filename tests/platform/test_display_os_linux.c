/* The Linux Display backend (src/display/display_os_linux.c: the pump and
 * the watcher thread) and the shared next-start backstop over it
 * (backstop.c), with the real display library, against the fake compositor
 * (fake_compositor.h). The backstop tests are what the Supervisor and the
 * app's start-up run.
 *
 * Nothing here reaches the real compositor: main points WAYLAND_DISPLAY at
 * a path that doesn't exist, and each test sets it to the socket this test
 * made (bs_display_os_open connects by $WAYLAND_DISPLAY; an absolute path is
 * used as it is). */
#include <errno.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../test.h"
#include "display/backstop.h"
#include "display/display_os.h"
#include "display/marker.h"
#include "fake_compositor.h"

static char run_dir[128];
static char sock[160];

/* An empty folder for the socket and the marker, under $TMPDIR when the
 * path fits a socket address (108 bytes), else /tmp. */
static void make_run_dir(void)
{
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0] || strlen(tmp) > 60)
        tmp = "/tmp";
    snprintf(run_dir, sizeof run_dir, "%s/bs-display-XXXXXX", tmp);
    if (!mkdtemp(run_dir)) {
        perror("mkdtemp");
        exit(99);
    }
    snprintf(sock, sizeof sock, "%s/wayland-fake", run_dir);
}

/* The TV: 3840x2160 at 60 (preferred), 59.94, 24 and 23.976. */
static const fc_mode TV[] = {
    {.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = true, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 59940, .preferred = false, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 24000, .preferred = false, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false},
};

static fc *start_at(const char *name, int current)
{
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    fc_output_add(c, name, "Sony", "TV", 1, TV, 4, current);
    return c;
}

static bs_display_os *open_ok(bs_display_answers *answers)
{
    setenv("WAYLAND_DISPLAY", sock, 1);
    char *error = NULL;
    bs_display_os *os = bs_display_os_open(answers, &error);
    if (!os) {
        fprintf(stderr, "opening the backend on the fake compositor failed: %s\n", error ? error : "?");
        exit(99);
    }
    return os;
}

/* ---- The watcher ------------------------------------------------------------ */

static sem_t woke;
static atomic_int wakes;

static void wake(void)
{
    atomic_fetch_add(&wakes, 1);
    sem_post(&woke);
}

/* The watcher's wake; the 5 s cap is only how long a broken build takes to
 * fail. */
static bool wait_woke(void)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 5;
    int rc;
    while ((rc = sem_timedwait(&woke, &until)) != 0 && errno == EINTR) {
    }
    return rc == 0;
}

static void watch_from_zero(bs_display_os *os)
{
    sem_init(&woke, 0, 0);
    atomic_store(&wakes, 0);
    CHECK(bs_display_os_set_wake(os, wake));
}

static void test_the_watcher_wakes_once_per_batch(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    watch_from_zero(os);

    bs_display_os_mode want = {.width = 3840, .height = 2160, .refresh_mhz = 23976}, pick;
    CHECK(bs_display_os_find_mode(os, NULL, &want, &pick));
    CHECK_INT(pick.refresh_mhz, 23976);
    uint32_t id = bs_display_os_set_mode(os, NULL, &pick);
    CHECK(id > 0);
    CHECK(wait_woke()); /* the answer arrived: the watcher saw it */
    CHECK_INT(answers.count, 0); /* nothing is read until the loop pumps */
    CHECK_INT(bs_display_os_pump(os, 0, 0), 0);
    bs_display_answer a;
    CHECK(bs_display_answers_take_id(&answers, id, &a) && a.applied);
    bs_display_os_info info;
    CHECK(bs_display_os_current_mode(os, NULL, &info));
    CHECK_INT(info.current.refresh_mhz, 23976);

    fc_output_remove(c, 0);
    CHECK(wait_woke());
    CHECK_INT(bs_display_os_pump(os, 0, 0), 0);
    CHECK(bs_display_answers_take(&answers, &a) && a.kind == BS_DISPLAY_ANSWER_GONE);
    CHECK_STR(a.display, "HDMI-A-2");
    CHECK(!bs_display_answers_take(&answers, &a));

    CHECK(bs_display_os_set_wake(os, NULL)); /* joins the watcher: the count is final */
    CHECK_INT(atomic_load(&wakes), 2);
    bs_display_os_close(os);
    sem_destroy(&woke);
    fc_stop(c);
}

static void test_a_lost_connection_wakes_once_and_the_pump_says_lost(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    watch_from_zero(os);
    fc_disconnect_clients(c);
    CHECK(wait_woke());
    CHECK_INT(bs_display_os_pump(os, 0, 0), -1);
    CHECK_INT(bs_display_os_pump(os, 0, 0), -1);
    bs_display_os_mode m = {.width = 3840, .height = 2160, .refresh_mhz = 23976};
    CHECK_INT(bs_display_os_set_mode(os, NULL, &m), 0);
    CHECK(bs_display_os_set_wake(os, NULL)); /* the watcher had ended; this joins it */
    CHECK_INT(atomic_load(&wakes), 1);
    bs_display_os_close(os);
    sem_destroy(&woke);
    fc_stop(c);
}

/* The adapter's deadline (DC-6): one wake about after_ms from now, with
 * nothing arrived; a later call replaces it, 0 cancels it. */
static void test_wake_after_wakes_once_and_can_be_cancelled(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    watch_from_zero(os);
    bs_display_os_wake_after(os, 30);
    CHECK(wait_woke());
    CHECK_INT(bs_display_os_pump(os, 0, 0), 0);
    CHECK_INT(answers.count, 0); /* nothing had arrived */
    bs_display_os_wake_after(os, 60000);
    bs_display_os_wake_after(os, 0);
    fc_output_set_current(c, 0, 3); /* something arrives: one wake for it */
    CHECK(wait_woke());
    CHECK_INT(bs_display_os_pump(os, 0, 0), 0);
    CHECK(bs_display_os_set_wake(os, NULL)); /* joins the watcher: the count is final */
    CHECK_INT(atomic_load(&wakes), 2);
    bs_display_os_close(os);
    sem_destroy(&woke);
    fc_stop(c);
}

static void test_a_pump_that_waits_returns_with_the_answer(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    bs_display_os_mode m = {.width = 3840, .height = 2160, .refresh_mhz = 23976};
    uint32_t id = bs_display_os_set_mode(os, NULL, &m);
    CHECK(id > 0);
    CHECK_INT(bs_display_os_pump(os, id, 5000), 0);
    bs_display_answer a;
    CHECK(bs_display_answers_take_id(&answers, id, &a) && a.applied);

    /* No answer: the pump gives up after its timeout, and the late answer
     * is read in by a later pump. */
    fc_on_apply(c, FC_SILENT, NULL);
    m.refresh_mhz = 60000;
    id = bs_display_os_set_mode(os, NULL, &m);
    CHECK(id > 0);
    CHECK_INT(bs_display_os_pump(os, id, 30), 0);
    CHECK(!bs_display_answers_has(&answers, id));
    fc_answer_held(c, FC_FAILED, "the TV said no");
    CHECK_INT(bs_display_os_pump(os, 0, 0), 0);
    CHECK(bs_display_answers_take_id(&answers, id, &a) && !a.applied);
    CHECK_STR(a.reason, "the TV said no");
    bs_display_os_close(os);
    fc_stop(c);
}

/* A pump that waits for an answer, and the connection goes instead: it
 * says lost (it said 0 before, as if it had timed out). */
static void test_a_pump_that_loses_the_connection_while_waiting_says_lost(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    fc_on_apply(c, FC_DISCONNECT, NULL);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    bs_display_os_mode m = {.width = 3840, .height = 2160, .refresh_mhz = 23976};
    uint32_t id = bs_display_os_set_mode(os, NULL, &m);
    CHECK(id > 0);
    CHECK_INT(bs_display_os_pump(os, id, 2000), -1);
    CHECK(!bs_display_answers_has(&answers, id));
    bs_display_os_close(os);
    fc_stop(c);
}

/* Codex R2N-1: the read a mode request does first (ticket 128) takes in a
 * removal of the very output it asks for, and the request then asks
 * nothing. The removal must still reach the answer queue (and the loop's
 * wake, when there is one), not wait in the library for later traffic. */
static void test_a_failed_request_still_delivers_the_removal_it_read(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    fc_output_remove(c, 0); /* in the socket, not read yet */
    bs_display_os_mode m = {.width = 3840, .height = 2160, .refresh_mhz = 23976};
    CHECK_INT(bs_display_os_set_mode(os, "HDMI-A-2", &m), 0);
    bs_display_answer a = {0};
    CHECK(bs_display_answers_take(&answers, &a) && a.kind == BS_DISPLAY_ANSWER_GONE);
    CHECK_STR(a.display, "HDMI-A-2");
    CHECK(!bs_display_answers_take(&answers, &a));
    bs_display_os_close(os);
    fc_stop(c);
}

/* Codex PX-4: an open with a deadline gives up on a compositor that
 * accepts the connection and answers nothing, and works again once it
 * answers. */
static void test_an_open_with_a_deadline_gives_up_on_a_wedged_compositor(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    fc_pause(c);
    setenv("WAYLAND_DISPLAY", sock, 1);
    bs_display_answers answers = {0};
    char *error = NULL;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    bs_display_os *os = bs_display_os_open_within(&answers, 200, &error);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK(!os);
    CHECK_STR(error ? error : "", "the Wayland compositor didn't answer within 200 ms");
    CHECK(ms >= 200 && ms < 5000);
    free(error);
    bs_display_os_close(os);
    fc_resume(c);
    error = NULL;
    os = bs_display_os_open_within(&answers, 5000, &error);
    CHECK(os != NULL);
    bs_display_os_info info;
    CHECK(os && bs_display_os_current_mode(os, "HDMI-A-2", &info));
    free(error);
    bs_display_os_close(os);
    fc_stop(c);
}

/* ---- The backstop over the real backend --------------------------------------- */

/* A marker for HDMI-A-2 at 3840x2160@refresh_mhz in the run folder;
 * returns its path (malloc'd). */
static char *write_marker(int32_t refresh_mhz)
{
    char dir[200];
    snprintf(dir, sizeof dir, "%s/cache", run_dir);
    mkdir(dir, 0700);
    char *path = bs_display_marker_path(dir);
    bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = refresh_mhz};
    CHECK_INT(bs_display_marker_write(path, &m), 0);
    return path;
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static void remove_marker(char *path)
{
    unlink(path);
    char dir[200];
    snprintf(dir, sizeof dir, "%s/cache", run_dir);
    rmdir(dir);
    free(path);
}

static void test_the_backstop_puts_a_leftover_mode_back(void)
{
    fc *c = start_at("HDMI-A-2", 3); /* left at 23.976 by a killed app */
    char *marker = write_marker(60000);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    char detail[256];
    CHECK_INT(bs_display_restore_marker(os, &answers, marker, 5000, detail, sizeof detail), BS_DISPLAY_RESTORE_DONE);
    CHECK_STR(detail, "put HDMI-A-2 back to 3840x2160@60.000 Hz; marker deleted");
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK_STR(fc_apply_at(c, 0).output, "HDMI-A-2");
    CHECK(!exists(marker));
    bs_display_os_close(os);
    remove_marker(marker);
    fc_stop(c);
}

/* HDR output's ticket 03: a marker that recorded HDR off puts HDR back
 * off with the mode, in one configuration; one already at the mode with
 * HDR still on is not "already back". */
static void test_the_backstop_puts_hdr_back_with_the_mode(void)
{
    for (int at = 3; at >= 0; at -= 3) { /* left at 23.976, then at 60 */
        fc *c = start_at("HDMI-A-2", at);
        fc_output_hdr(c, 0, true, true, true); /* HDR left on by a killed app */
        char dir[200];
        snprintf(dir, sizeof dir, "%s/cache", run_dir);
        mkdir(dir, 0700);
        char *marker = bs_display_marker_path(dir);
        bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = 60000,
                               .hdr = BS_DISPLAY_FLAG_OFF, .wcg = BS_DISPLAY_FLAG_ON};
        CHECK_INT(bs_display_marker_write(marker, &m), 0);
        bs_display_answers answers = {0};
        bs_display_os *os = open_ok(&answers);
        char detail[256];
        CHECK_INT(bs_display_restore_marker(os, &answers, marker, 5000, detail, sizeof detail),
                  BS_DISPLAY_RESTORE_DONE);
        CHECK_STR(detail, "put HDMI-A-2 back to 3840x2160@60.000 Hz, HDR off; marker deleted");
        CHECK_INT(fc_counts_now(c).applies, 1);
        CHECK_INT(fc_apply_at(c, 0).hdr, 0);
        CHECK_INT(fc_apply_at(c, 0).wcg, -1); /* already as recorded */
        CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
        CHECK(!exists(marker));
        bs_display_os_close(os);
        remove_marker(marker);
        fc_stop(c);
    }
}

static void test_the_backstop_only_deletes_the_marker_when_the_mode_is_already_back(void)
{
    fc *c = start_at("HDMI-A-2", 0);
    char *marker = write_marker(60000);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    char detail[256];
    CHECK_INT(bs_display_restore_marker(os, &answers, marker, 5000, detail, sizeof detail),
              BS_DISPLAY_RESTORE_ALREADY);
    CHECK_STR(detail, "HDMI-A-2 is already at 3840x2160@60.000 Hz; marker deleted");
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 0);
    CHECK(!exists(marker));
    bs_display_os_close(os);
    remove_marker(marker);
    fc_stop(c);
}

static void test_a_refused_restore_keeps_the_marker_and_gives_the_reason(void)
{
    fc *c = start_at("HDMI-A-2", 3);
    fc_on_apply(c, FC_FAILED, "the TV said no");
    char *marker = write_marker(60000);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    char detail[256];
    CHECK_INT(bs_display_restore_marker(os, &answers, marker, 5000, detail, sizeof detail),
              BS_DISPLAY_RESTORE_FAILED);
    CHECK_STR(detail, "putting HDMI-A-2 back to 3840x2160@60.000 Hz failed: the TV said no; the marker stays");
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 23976);
    CHECK(exists(marker));
    bs_display_os_close(os);
    remove_marker(marker);
    fc_stop(c);
}

static void test_a_restore_with_no_answer_keeps_the_marker(void)
{
    fc *c = start_at("HDMI-A-2", 3);
    fc_on_apply(c, FC_SILENT, NULL);
    char *marker = write_marker(60000);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    char detail[256];
    CHECK_INT(bs_display_restore_marker(os, &answers, marker, 50, detail, sizeof detail), BS_DISPLAY_RESTORE_FAILED);
    CHECK_STR(detail, "putting HDMI-A-2 back to 3840x2160@60.000 Hz got no answer; the marker stays");
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK(exists(marker));
    bs_display_os_close(os);
    remove_marker(marker);
    fc_stop(c);
}

static void test_a_marker_for_a_display_that_is_not_there_stays(void)
{
    fc *c = start_at("DP-1", 3);
    char *marker = write_marker(60000);
    bs_display_answers answers = {0};
    bs_display_os *os = open_ok(&answers);
    char detail[256];
    CHECK_INT(bs_display_restore_marker(os, &answers, marker, 5000, detail, sizeof detail),
              BS_DISPLAY_RESTORE_FAILED);
    CHECK_STR(detail, "the display-mode marker names HDMI-A-2, which isn't connected; it stays for later");
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 0);
    CHECK(exists(marker));
    bs_display_os_close(os);
    remove_marker(marker);
    fc_stop(c);
}

int main(void)
{
    /* Never the real compositor: only the socket this test makes. */
    unsetenv("WAYLAND_SOCKET");
    setenv("WAYLAND_DISPLAY", "/nonexistent/bigscreen-test", 1);
    make_run_dir();

    RUN(test_the_watcher_wakes_once_per_batch);
    RUN(test_a_lost_connection_wakes_once_and_the_pump_says_lost);
    RUN(test_wake_after_wakes_once_and_can_be_cancelled);
    RUN(test_a_pump_that_waits_returns_with_the_answer);
    RUN(test_a_pump_that_loses_the_connection_while_waiting_says_lost);
    RUN(test_a_failed_request_still_delivers_the_removal_it_read);
    RUN(test_an_open_with_a_deadline_gives_up_on_a_wedged_compositor);
    RUN(test_the_backstop_puts_a_leftover_mode_back);
    RUN(test_the_backstop_puts_hdr_back_with_the_mode);
    RUN(test_the_backstop_only_deletes_the_marker_when_the_mode_is_already_back);
    RUN(test_a_refused_restore_keeps_the_marker_and_gives_the_reason);
    RUN(test_a_restore_with_no_answer_keeps_the_marker);
    RUN(test_a_marker_for_a_display_that_is_not_there_stays);

    rmdir(run_dir);
    return test_report();
}
