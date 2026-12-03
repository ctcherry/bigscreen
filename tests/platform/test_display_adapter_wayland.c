/* The Display adapter (src/platform/display_port.c) over the real Linux
 * backend and display library, against the fake compositor
 * (fake_compositor.h): a lost connection is survived by connecting again,
 * once (DC-6, ADR 0006's amendment).
 *
 * Nothing here reaches the real compositor: main points WAYLAND_DISPLAY at
 * the socket this test made under $TMPDIR (or /tmp), and unsets
 * WAYLAND_SOCKET. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../test.h"
#include "core/log.h"
#include "display/marker.h"
#include "fake_compositor.h"
#include "platform/display_port.h"

static char run_dir[128];
static char sock[160];
static char cache[200];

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
    snprintf(cache, sizeof cache, "%s/cache", run_dir);
    if (mkdir(cache, 0700) != 0) {
        perror("mkdir");
        exit(99);
    }
}

static const fc_mode TV[] = {
    {.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = true, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 59940, .preferred = false, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 24000, .preferred = false, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false},
};

static const bs_display_mode FILM = {.width = 3840, .height = 2160, .refresh_hz = 23.976};
static const bs_display_mode PAL = {.width = 3840, .height = 2160, .refresh_hz = 24};

/* Log lines containing `log_watch`, counted (and still printed). */
static const char *log_watch;
static int log_seen;

static void log_sink(void *self, bs_log_level level, const char *module, const char *message)
{
    fprintf(stderr, "%s: %s: %s\n", bs_log_level_name(level), module, message);
    if (log_watch && strstr(message, log_watch))
        log_seen++;
}

typedef struct answers {
    int applied, failed;
} answers;

static void deliver(void *ctx, bool applied)
{
    answers *a = ctx;
    if (applied)
        a->applied++;
    else
        a->failed++;
}

/* Drains until `want` answers in all have come; the cap is only how long a
 * broken build takes to fail. */
static bool drain_until(bs_display_adapter *ad, answers *got, int want)
{
    for (int i = 0; i < 5000 && got->applied + got->failed < want; i++) {
        bs_display_adapter_drain(ad, deliver, NULL, NULL, got);
        usleep(1000);
    }
    return got->applied + got->failed >= want;
}

static void test_a_protocol_error_is_survived_by_connecting_again(void)
{
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
    fc_on_apply(c, FC_PROTOCOL_ERROR, NULL);
    log_watch = "lost the connection";
    log_seen = 0;
    bs_display_adapter *ad = bs_display_adapter_create(cache, NULL);
    const bs_display_port *port = bs_display_adapter_port(ad);
    answers got = {0};
    CHECK(port->request_mode(port->self, &FILM));
    CHECK(drain_until(ad, &got, 1));
    CHECK_INT(got.failed, 1); /* the Display stayed at 60 */
    CHECK_INT(log_seen, 1);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).clients, 2);
    /* Switching carries on over the new connection. */
    fc_on_apply(c, FC_APPLIED, NULL);
    CHECK(port->request_mode(port->self, &PAL));
    CHECK(drain_until(ad, &got, 2));
    CHECK_INT(got.applied, 1);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 24000);
    bs_display_adapter_destroy(ad); /* puts 60 back over the new connection */
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
    char *marker = bs_display_marker_path(cache);
    CHECK(access(marker, F_OK) != 0);
    free(marker);
    fc_stop(c);
}

static void test_a_compositor_that_closes_twice_ends_switching(void)
{
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
    log_watch = "lost the connection";
    log_seen = 0;
    bs_display_adapter *ad = bs_display_adapter_create(cache, NULL);
    const bs_display_port *port = bs_display_adapter_port(ad);
    answers got = {0};
    fc_disconnect_clients(c);
    for (int i = 0; i < 5000 && log_seen < 1; i++) {
        bs_display_adapter_drain(ad, deliver, NULL, NULL, &got);
        usleep(1000);
    }
    CHECK_INT(log_seen, 1);
    bs_display_mode now;
    CHECK(port->current_mode(port->self, &now)); /* connected again */
    fc_disconnect_clients(c);
    for (int i = 0; i < 5000 && log_seen < 2; i++) {
        bs_display_adapter_drain(ad, deliver, NULL, NULL, &got);
        usleep(1000);
    }
    CHECK_INT(log_seen, 2);
    CHECK(!port->current_mode(port->self, &now));
    CHECK(!port->request_mode(port->self, &FILM));
    for (int i = 0; i < 10; i++)
        CHECK_INT((int)bs_display_adapter_drain(ad, deliver, NULL, NULL, &got), 0);
    CHECK_INT(log_seen, 2);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).clients, 2);
    bs_display_adapter_destroy(ad);
    fc_stop(c);
}

int main(void)
{
    /* Never the real compositor: only the socket this test makes. */
    unsetenv("WAYLAND_SOCKET");
    make_run_dir();
    setenv("WAYLAND_DISPLAY", sock, 1);
    bs_log_set_sink(log_sink, NULL);

    RUN(test_a_protocol_error_is_survived_by_connecting_again);
    RUN(test_a_compositor_that_closes_twice_ends_switching);

    rmdir(cache);
    rmdir(run_dir);
    return test_report();
}
