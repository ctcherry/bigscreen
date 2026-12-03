/* The display library (src/display/display.c) against the fake compositor
 * (fake_compositor.h): outputs and modes as KWin announces them, an apply
 * answered step by step, outputs and modes going away, the connection
 * lost, wlr, a compositor offering both KDE's and wlr's, and one with no
 * output management.
 *
 * Nothing here reaches the real compositor: main points WAYLAND_DISPLAY at
 * a path that doesn't exist, and every connection names the socket this
 * test made under $TMPDIR (or /tmp).
 *
 * The library reads what has arrived before it names an object in a
 * request, so a mode the compositor destroyed (below device version 26) is
 * never named (DC-6, design D-display-tests step 8). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../test.h"
#include "display/display.h"
#include "fake_compositor.h"

static char run_dir[128];
static char sock[160];

/* An empty folder for the socket, under $TMPDIR when the path fits a
 * socket address (108 bytes), else /tmp. */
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

static fc *start_with(const fc_options *o)
{
    fc *c = fc_start(sock, o);
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
    return c;
}

static fc *start(fc_shape shape, uint32_t device_version)
{
    return start_with(&(fc_options){.shape = shape, .device_version = device_version});
}

static bs_display *connect_ok(void)
{
    char *error = NULL;
    bs_display *d = bs_display_connect(sock, &error);
    if (!d) {
        fprintf(stderr, "connecting to the fake compositor failed: %s\n", error ? error : "?");
        exit(99);
    }
    return d;
}

static void test_outputs_through_the_registry_are_listed_with_their_modes(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_backend_of(d), BS_DISPLAY_BACKEND_KDE);
    CHECK_STR(bs_display_backend_label(d), "KDE (kde_output_management_v2 v22)");
    CHECK_INT(bs_display_output_count(d), 1);
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_STR(o.name, "HDMI-A-2");
    CHECK_STR(o.description, "Sony TV");
    CHECK(o.enabled && o.has_priority);
    CHECK_INT(o.priority, 1);
    CHECK_INT(o.mode_count, 4);
    CHECK_INT(o.current, 0);
    CHECK(o.modes[0].preferred && !o.modes[1].preferred);
    CHECK_INT(o.modes[3].width, 3840);
    CHECK_INT(o.modes[3].height, 2160);
    CHECK_INT(o.modes[3].refresh_mhz, 23976);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_outputs_as_globals_are_listed_and_a_removed_global_is_gone(void)
{
    fc *c = start(FC_KDE_GLOBALS, 0);
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_backend_of(d), BS_DISPLAY_BACKEND_KDE);
    CHECK_INT(bs_display_output_count(d), 1);
    bs_display_output o;
    CHECK(bs_display_output_find(d, "HDMI-A-2", &o));
    CHECK_INT(o.mode_count, 4);
    CHECK_INT(o.current, 0);
    CHECK_STR(o.description, "Sony TV");

    fc_output_remove(c, 0); /* wl_registry.global_remove */
    CHECK_INT(bs_display_dispatch(d), 0);
    bs_display_change ch;
    CHECK(bs_display_take_change(d, &ch) && !ch.back);
    CHECK_STR(ch.name, "HDMI-A-2");
    CHECK_INT(bs_display_output_count(d), 0);
    CHECK(!bs_display_output_find(d, "HDMI-A-2", &o));

    /* It comes back as a new global. */
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
    CHECK_INT(bs_display_dispatch(d), 0); /* the global: the bind goes out at the end of the pump */
    fc_sync(c);                           /* bound, and the device's events sent */
    CHECK_INT(bs_display_dispatch(d), 0); /* read */
    CHECK(bs_display_take_change(d, &ch) && ch.back);
    CHECK_STR(ch.name, "HDMI-A-2");
    CHECK_INT(bs_display_output_count(d), 1);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_the_default_output_is_the_enabled_one_with_the_lowest_priority(void)
{
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    fc_output_add(c, "DP-1", "Dell", "Monitor", 2, TV, 4, 0);
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_output_count(d), 2);
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_STR(o.name, "HDMI-A-2");
    CHECK(bs_display_output_find(d, "", &o));
    CHECK_STR(o.name, "HDMI-A-2");
    /* A request for the default output goes to that one. */
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_STR(fc_apply_at(c, 0).output, "HDMI-A-2");
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
    CHECK_INT(fc_output_current(c, 1).refresh_mhz, 23976);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* HDR output's ticket 03: an HDR-capable output reports its HDR, and a
 * request sets the rate and HDR in one configuration. */
static void test_hdr_goes_with_the_mode_in_one_configuration(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    fc_output_hdr(c, 0, true, false, true);
    bs_display *d = connect_ok();
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK(o.hdr_capable);
    CHECK_INT(o.hdr, BS_DISPLAY_FLAG_OFF);
    CHECK_INT(o.wcg, BS_DISPLAY_FLAG_ON);
    uint32_t id = bs_display_request(d, NULL, 3840, 2160, 23976, BS_DISPLAY_FLAG_ON, BS_DISPLAY_FLAG_KEEP);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_counts_now(c).applies, 1);
    fc_apply a = fc_apply_at(c, 0);
    CHECK_INT(a.refresh_mhz, 23976);
    CHECK_INT(a.hdr, 1);
    CHECK_INT(a.wcg, -1); /* left alone */
    fc_sync(c);
    bs_display_dispatch(d);
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_INT(o.hdr, BS_DISPLAY_FLAG_ON);
    /* A plain mode request leaves HDR alone. */
    id = bs_display_request_mode(d, NULL, 3840, 2160, 60000);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_apply_at(c, 1).hdr, -1);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* HDR is asked only of an output that says it can do it, through a
 * management that can set it (v4+). */
static void test_hdr_is_not_asked_of_an_output_that_cant(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    bs_display *d = connect_ok();
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK(!o.hdr_capable);
    CHECK_INT(bs_display_request(d, NULL, 3840, 2160, 23976, BS_DISPLAY_FLAG_ON, BS_DISPLAY_FLAG_KEEP), 0);
    CHECK_INT(fc_counts_now(c).applies, 0);
    bs_display_disconnect(d);
    fc_stop(c);

    c = start_with(&(fc_options){.shape = FC_KDE_REGISTRY, .management_version = 3});
    fc_output_hdr(c, 0, true, false, false);
    d = connect_ok();
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK(!o.hdr_capable);
    CHECK_INT(o.hdr, BS_DISPLAY_FLAG_OFF); /* still reported */
    CHECK_INT(bs_display_request(d, NULL, 3840, 2160, 23976, BS_DISPLAY_FLAG_ON, BS_DISPLAY_FLAG_KEEP), 0);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_a_disabled_output_has_no_current_mode(void)
{
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, -1);
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_output_count(d), 1);
    bs_display_output o;
    CHECK(bs_display_output_at(d, 0, &o));
    CHECK_STR(o.name, "HDMI-A-2");
    CHECK(!o.enabled);
    CHECK_INT(o.current, -1);
    CHECK_INT(o.mode_count, 4);
    /* Not the default, and nothing is asked of it. */
    CHECK(!bs_display_output_find(d, NULL, &o));
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 23976), 0);
    CHECK_INT(bs_display_request_mode(d, "HDMI-A-2", 3840, 2160, 23976), 0);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 0);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_an_apply_is_answered_step_by_step(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    fc_on_apply(c, FC_SILENT, NULL);
    bs_display *d = connect_ok();
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    CHECK(id > 0);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 1);
    fc_apply a = fc_apply_at(c, 0);
    CHECK_STR(a.output, "HDMI-A-2");
    CHECK_INT(a.mode, 3);
    CHECK_INT(a.refresh_mhz, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_dispatch(d), 0);
    CHECK(!bs_display_take_result(d, &r)); /* nothing yet */
    fc_answer_held(c, FC_APPLIED, NULL);
    CHECK_INT(bs_display_dispatch(d), 0);
    CHECK(bs_display_take_result(d, &r) && r.id == id && r.applied);
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_INT(o.current, 3);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 23976);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_failed_carries_the_compositors_reason(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    fc_on_apply(c, FC_FAILED, "the TV said no");
    bs_display *d = connect_ok();
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 24000);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 0);
    CHECK_INT(r.id, id);
    CHECK_STR(r.reason, "the TV said no");
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_INT(o.current, 0); /* still at 60 */
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
    bs_display_disconnect(d);
    fc_stop(c);

    /* Below management version 12 there's no failure_reason: no reason. */
    c = start_with(&(fc_options){.shape = FC_KDE_REGISTRY, .management_version = 11});
    fc_on_apply(c, FC_FAILED, "the TV said no");
    d = connect_ok();
    CHECK_STR(bs_display_backend_label(d), "KDE (kde_output_management_v2 v11)");
    id = bs_display_request_mode(d, NULL, 3840, 2160, 24000);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 0);
    CHECK_STR(r.reason, "");
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_silence_times_the_wait_out(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    fc_on_apply(c, FC_SILENT, NULL);
    bs_display *d = connect_ok();
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 30, &r), -1);
    /* A late answer still comes in, and the connection is fine. */
    fc_answer_held(c, FC_APPLIED, NULL);
    CHECK_INT(bs_display_dispatch(d), 0);
    CHECK(bs_display_take_result(d, &r) && r.id == id && r.applied);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_an_output_removed_mid_request_is_gone_and_comes_back_as_new(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    fc_on_apply(c, FC_SILENT, NULL);
    bs_display *d = connect_ok();
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK_INT(fc_apply_at(c, 0).refresh_mhz, 23976);
    fc_output_remove(c, 0); /* the TV goes mid-request */
    CHECK_INT(bs_display_dispatch(d), 0);
    bs_display_change ch;
    CHECK(bs_display_take_change(d, &ch) && !ch.back);
    CHECK_STR(ch.name, "HDMI-A-2");
    CHECK_INT(bs_display_output_count(d), 0);
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 60000), 0); /* nothing to ask */
    fc_answer_held(c, FC_FAILED, "output removed");
    CHECK_INT(bs_display_dispatch(d), 0);
    bs_display_result r;
    CHECK(bs_display_take_result(d, &r) && r.id == id && !r.applied);
    CHECK_STR(r.reason, "output removed");

    /* It comes back as a new object, reported back by name. */
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
    CHECK_INT(bs_display_dispatch(d), 0);
    CHECK(bs_display_take_change(d, &ch) && ch.back);
    CHECK_STR(ch.name, "HDMI-A-2");
    CHECK_INT(bs_display_output_count(d), 1);
    fc_on_apply(c, FC_APPLIED, NULL);
    id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_a_removed_mode_is_no_longer_offered(void)
{
    fc *c = start(FC_KDE_REGISTRY, 25);
    bs_display *d = connect_ok();
    fc_mode_remove(c, 0, 3);
    fc_mode_remove(c, 0, 2);
    CHECK_INT(bs_display_dispatch(d), 0);
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_INT(o.mode_count, 2);
    CHECK_INT(o.current, 0);
    CHECK_INT(bs_display_modes_pick(o.modes, o.mode_count, &(bs_display_os_mode){.width = 3840, .height = 2160, .refresh_mhz = 23976}), -1);
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 23976), 0);
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 24000), 0);
    /* The modes left still switch. */
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 59940);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_apply_at(c, 0).mode, 1);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* Below mode version 26 the compositor destroys a removed mode at once
 * (kde-output-device-v2.xml), so naming it after that is a protocol error,
 * fatal to the connection (DC-6). The request reads what has arrived
 * first: the mode is gone, nothing is asked, and the connection lives. The
 * race between that read and the flush is left; the adapter reconnects. */
static void test_a_mode_removed_below_version_26_is_read_before_it_is_named(void)
{
    fc *c = start(FC_KDE_REGISTRY, 25);
    bs_display *d = connect_ok();
    fc_mode_remove(c, 0, 3);
    fc_mode_remove(c, 0, 2);
    /* `removed` not read yet: the request reads it first. */
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 23976), 0);
    CHECK(!bs_display_lost(d));
    CHECK_INT(bs_display_dispatch(d), 0);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 0);
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_INT(o.mode_count, 2);
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 59940);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    bs_display_disconnect(d);
    fc_stop(c);

    /* At version 26 the object lives until the client releases it. The
     * request reads `removed` the same way, and the release queued while
     * dispatching it went out at the end of that read. */
    c = start(FC_KDE_REGISTRY, 26);
    d = connect_ok();
    fc_mode_remove(c, 0, 3);
    fc_mode_remove(c, 0, 2);
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 23976), 0);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).mode_releases, 2);
    CHECK_INT(fc_counts_now(c).applies, 0);
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_INT(o.mode_count, 2);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* DC-15: an output that went away is released (device v21+, its modes at
 * v26+) and freed at the next dispatch, not kept until the connection
 * closes. */
static void test_a_removed_output_is_released(void)
{
    fc *c = start(FC_KDE_REGISTRY, 26);
    bs_display *d = connect_ok();
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).live_devices, 1);
    CHECK_INT(fc_counts_now(c).live_modes, 4);
    fc_output_remove(c, 0);
    CHECK_INT(bs_display_dispatch(d), 0); /* `removed`: gone */
    CHECK_INT(bs_display_dispatch(d), 0); /* swept: released */
    fc_sync(c);
    fc_counts n = fc_counts_now(c);
    CHECK_INT(n.device_releases, 1);
    CHECK_INT(n.live_devices, 0);
    CHECK_INT(n.live_modes, 0);
    CHECK_INT(bs_display_output_count(d), 0);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* A TV power-cycled every day for weeks: the list doesn't grow. */
static void test_power_cycling_the_tv_does_not_grow_the_list(void)
{
    fc *c = start(FC_KDE_REGISTRY, 26);
    bs_display *d = connect_ok();
    bs_display_change ch;
    int tv = 0; /* the fake gives each output added a new index */
    for (int i = 0; i < 50; i++) {
        fc_output_remove(c, tv);
        CHECK_INT(bs_display_dispatch(d), 0);
        tv = fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
        CHECK_INT(bs_display_dispatch(d), 0);
        while (bs_display_take_change(d, &ch)) {
        }
    }
    CHECK_INT(bs_display_dispatch(d), 0);
    fc_sync(c);
    fc_counts n = fc_counts_now(c);
    CHECK_INT(n.live_devices, 1);
    CHECK_INT(n.live_modes, 4);
    CHECK_INT(n.device_releases, 50);
    CHECK_INT(bs_display_output_count(d), 1);
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* Below device version 21 there's no release: the client drops its side
 * (the compositor keeps its objects until the connection ends), and the
 * output coming back as a new global still works. */
static void test_below_version_21_a_gone_output_is_dropped_locally_and_can_come_back(void)
{
    fc *c = start(FC_KDE_GLOBALS, 0);
    bs_display *d = connect_ok();
    bs_display_change ch;
    int tv = 0;
    for (int i = 0; i < 3; i++) {
        fc_output_remove(c, tv);
        CHECK_INT(bs_display_dispatch(d), 0);
        CHECK(bs_display_take_change(d, &ch) && !ch.back);
        CHECK_INT(bs_display_dispatch(d), 0); /* swept */
        CHECK_INT(bs_display_output_count(d), 0);
        tv = fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, 0);
        CHECK_INT(bs_display_dispatch(d), 0); /* the global: the bind goes out */
        fc_sync(c);
        CHECK_INT(bs_display_dispatch(d), 0); /* the device's events */
        CHECK(bs_display_take_change(d, &ch) && ch.back);
        CHECK_INT(bs_display_output_count(d), 1);
    }
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).device_releases, 0);
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_output_current(c, tv).refresh_mhz, 23976);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_a_lost_connection_ends_every_call_and_a_new_one_works(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    bs_display *d = connect_ok();
    fc_disconnect_clients(c);
    CHECK_INT(bs_display_dispatch(d), -1);
    CHECK_INT(bs_display_dispatch(d), -1);
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 23976), 0);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, 1, 1000, &r), -1);
    bs_display_disconnect(d);
    /* A second connection works: the compositor keeps listening. */
    d = connect_ok();
    CHECK_INT(bs_display_output_count(d), 1);
    CHECK_INT(fc_counts_now(c).clients, 2);
    bs_display_disconnect(d);

    /* Lost while a request waits. */
    fc_on_apply(c, FC_DISCONNECT, NULL);
    d = connect_ok();
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    CHECK(id > 0);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), -1);
    CHECK_INT(bs_display_dispatch(d), -1);
    bs_display_disconnect(d);

    /* Lost to a protocol error, and a new connection works. */
    fc_on_apply(c, FC_PROTOCOL_ERROR, NULL);
    d = connect_ok();
    id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    CHECK(id > 0);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), -1);
    CHECK_INT(bs_display_dispatch(d), -1);
    bs_display_disconnect(d);
    fc_on_apply(c, FC_APPLIED, NULL);
    d = connect_ok();
    id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_counts_now(c).clients, 5);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* Why the connection went, for one log line. */
static void test_the_reason_for_a_lost_connection(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    bs_display *d = connect_ok();
    char why[128];
    bs_display_lost_reason(d, why, sizeof why);
    CHECK_STR(why, "");
    CHECK(!bs_display_lost(d));
    fc_on_apply(c, FC_PROTOCOL_ERROR, NULL);
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), -1);
    CHECK(bs_display_lost(d));
    bs_display_lost_reason(d, why, sizeof why);
    CHECK_STR(why, "protocol error 0 on kde_output_configuration_v2");
    bs_display_disconnect(d);

    /* The compositor closes the connection. The run gives this text (the
     * end of the stream, not an errno), pinned here. */
    d = connect_ok();
    fc_disconnect_clients(c);
    CHECK_INT(bs_display_dispatch(d), -1);
    CHECK(bs_display_lost(d));
    bs_display_lost_reason(d, why, sizeof why);
    CHECK_STR(why, "the compositor closed the connection");
    bs_display_disconnect(d);
    fc_stop(c);
}

/* An answer that arrived just before the connection went is still the
 * answer. */
static void test_an_answer_read_with_the_loss_is_still_returned(void)
{
    fc *c = start(FC_KDE_REGISTRY, 0);
    bs_display *d = connect_ok();
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    fc_sync(c); /* applied, and the answer sent */
    fc_disconnect_clients(c);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(r.id, id);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* 1080i50 listed before 1080p50, both 1920x1080 at 50 Hz (DC-9). */
static const fc_mode I50_FIRST[] = {
    {.width = 1920, .height = 1080, .refresh_mhz = 60000, .preferred = true, .interlaced = false},
    {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = true},
    {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = false},
};

/* From device version 24 the cvt event's flags mark the interlaced mode,
 * and the progressive one is asked for. */
static void test_a_progressive_mode_is_taken_before_an_interlaced_one(void)
{
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY, .device_version = 26});
    fc_output_add(c, "HDMI-A-1", "LG", "TV", 1, I50_FIRST, 3, 0);
    bs_display *d = connect_ok();
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK(o.mode_count == 3 && o.modes[1].interlaced && !o.modes[2].interlaced && !o.modes[0].interlaced);
    uint32_t id = bs_display_request_mode(d, NULL, 1920, 1080, 50000);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_apply_at(c, 0).mode, 2);
    CHECK(!fc_apply_at(c, 0).interlaced);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* Below device version 24 there's no cvt event: the compositor doesn't
 * say, and the first listed is taken, as before. */
static void test_below_version_24_the_first_listed_is_taken(void)
{
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY, .device_version = 23});
    fc_output_add(c, "HDMI-A-1", "LG", "TV", 1, I50_FIRST, 3, 0);
    bs_display *d = connect_ok();
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK(o.mode_count == 3 && !o.modes[1].interlaced);
    uint32_t id = bs_display_request_mode(d, NULL, 1920, 1080, 50000);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_apply_at(c, 0).mode, 1);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_wlr_lists_applies_and_is_cancelled(void)
{
    fc *c = start(FC_WLR, 0);
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_backend_of(d), BS_DISPLAY_BACKEND_WLR);
    CHECK_STR(bs_display_backend_label(d), "wlroots (zwlr_output_manager_v1 v4, untested)");
    CHECK_INT(bs_display_output_count(d), 1);
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_STR(o.name, "HDMI-A-2");
    CHECK_STR(o.description, "TV");
    CHECK_INT(o.mode_count, 4);
    CHECK_INT(o.current, 0);
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_STR(fc_apply_at(c, 0).output, "HDMI-A-2");
    CHECK_INT(fc_apply_at(c, 0).refresh_mhz, 23976);
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_INT(o.current, 3);
    fc_on_apply(c, FC_CANCELLED, NULL);
    id = bs_display_request_mode(d, NULL, 3840, 2160, 60000);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 0);
    CHECK_CONTAINS(r.reason, "cancelled");
    fc_output_remove(c, 0);
    CHECK_INT(bs_display_dispatch(d), 0);
    bs_display_change ch;
    CHECK(bs_display_take_change(d, &ch) && !ch.back);
    CHECK_STR(ch.name, "HDMI-A-2");
    CHECK_INT(bs_display_output_count(d), 0);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* wlr's duties as a client (Codex R2N-4): every configuration names every
 * head, a disabled one through disable_head (the fake posts a protocol
 * error otherwise), and carries the serial of the last `done` (the fake
 * cancels an older one). The TV and a disabled second output; the
 * compositor's state moves between the two requests, so the serial does. */
static void test_wlr_names_every_head_with_the_current_serial(void)
{
    fc *c = start(FC_WLR, 0);
    fc_output_add(c, "DP-1", "Dell", "Monitor", 2, TV, 2, -1);
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_output_count(d), 2);
    bs_display_output o;
    CHECK(bs_display_output_find(d, "DP-1", &o) && !o.enabled);
    uint32_t id = bs_display_request_mode(d, "HDMI-A-2", 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_STR(fc_apply_at(c, 0).output, "HDMI-A-2");
    CHECK_INT(fc_apply_at(c, 0).refresh_mhz, 23976);
    fc_output_set_current(c, 0, 2); /* the compositor changes it: a new serial */
    id = bs_display_request_mode(d, "HDMI-A-2", 3840, 2160, 60000);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_counts_now(c).applies, 2);
    CHECK_INT(fc_apply_at(c, 1).refresh_mhz, 60000);
    CHECK(bs_display_output_find(d, "HDMI-A-2", &o));
    CHECK_INT(o.current, 0);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* The state moves on between create_configuration and apply: the
 * compositor cancels the stale configuration, and the next request, with
 * the new serial, applies. */
static void test_wlr_a_configuration_with_a_stale_serial_is_cancelled(void)
{
    fc *c = start(FC_WLR, 0);
    fc_output_add(c, "DP-1", "Dell", "Monitor", 2, TV, 2, -1);
    bs_display *d = connect_ok();
    fc_wlr_change_during_next_configuration(c);
    uint32_t id = bs_display_request_mode(d, "HDMI-A-2", 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 0);
    CHECK_CONTAINS(r.reason, "cancelled");
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000); /* not applied */
    id = bs_display_request_mode(d, "HDMI-A-2", 3840, 2160, 23976);
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 23976);
    bs_display_disconnect(d);
    fc_stop(c);
}

/* A compositor offering both KDE's and wlroots' output management: KDE is
 * used, and its outputs are listed. The wlr manager is not bound at all, so
 * no head of its can arrive for a proxy the library dropped (which lost the
 * connection with no outputs; DC-8's fix, design D-display-tests 5.1). */
static void test_a_compositor_offering_both_gets_kde_and_its_outputs(void)
{
    fc *c = start_with(&(fc_options){.shape = FC_KDE_REGISTRY, .also_wlr = true});
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_backend_of(d), BS_DISPLAY_BACKEND_KDE);
    CHECK_INT(bs_display_output_count(d), 1);
    bs_display_output o;
    CHECK(bs_display_output_find(d, NULL, &o));
    CHECK_STR(o.name, "HDMI-A-2");
    CHECK_INT(o.mode_count, 4);
    CHECK_INT(bs_display_dispatch(d), 0);
    uint32_t id = bs_display_request_mode(d, NULL, 3840, 2160, 23976);
    bs_display_result r;
    CHECK_INT(bs_display_wait(d, id, 5000, &r), 1);
    bs_display_disconnect(d);
    fc_stop(c);
}

static void test_no_output_management_cannot_switch(void)
{
    fc *c = start(FC_NONE, 0);
    bs_display *d = connect_ok();
    CHECK_INT(bs_display_backend_of(d), BS_DISPLAY_BACKEND_NONE);
    CHECK_STR(bs_display_backend_label(d), "none (the compositor offers no output management)");
    CHECK_INT(bs_display_output_count(d), 0);
    CHECK_INT(bs_display_request_mode(d, NULL, 3840, 2160, 23976), 0);
    CHECK_INT(bs_display_dispatch(d), 0);
    bs_display_disconnect(d);
    fc_stop(c);
}

int main(void)
{
    /* Never the real compositor: only the socket this test makes. */
    unsetenv("WAYLAND_SOCKET");
    setenv("WAYLAND_DISPLAY", "/nonexistent/bigscreen-test", 1);
    make_run_dir();

    RUN(test_outputs_through_the_registry_are_listed_with_their_modes);
    RUN(test_outputs_as_globals_are_listed_and_a_removed_global_is_gone);
    RUN(test_the_default_output_is_the_enabled_one_with_the_lowest_priority);
    RUN(test_a_disabled_output_has_no_current_mode);
    RUN(test_hdr_goes_with_the_mode_in_one_configuration);
    RUN(test_hdr_is_not_asked_of_an_output_that_cant);
    RUN(test_an_apply_is_answered_step_by_step);
    RUN(test_failed_carries_the_compositors_reason);
    RUN(test_silence_times_the_wait_out);
    RUN(test_an_output_removed_mid_request_is_gone_and_comes_back_as_new);
    RUN(test_a_removed_mode_is_no_longer_offered);
    RUN(test_a_mode_removed_below_version_26_is_read_before_it_is_named);
    RUN(test_a_removed_output_is_released);
    RUN(test_power_cycling_the_tv_does_not_grow_the_list);
    RUN(test_below_version_21_a_gone_output_is_dropped_locally_and_can_come_back);
    RUN(test_a_lost_connection_ends_every_call_and_a_new_one_works);
    RUN(test_the_reason_for_a_lost_connection);
    RUN(test_an_answer_read_with_the_loss_is_still_returned);
    RUN(test_a_progressive_mode_is_taken_before_an_interlaced_one);
    RUN(test_below_version_24_the_first_listed_is_taken);
    RUN(test_wlr_lists_applies_and_is_cancelled);
    RUN(test_wlr_names_every_head_with_the_current_serial);
    RUN(test_wlr_a_configuration_with_a_stale_serial_is_cancelled);
    RUN(test_a_compositor_offering_both_gets_kde_and_its_outputs);
    RUN(test_no_output_management_cannot_switch);

    rmdir(run_dir);
    return test_report();
}
