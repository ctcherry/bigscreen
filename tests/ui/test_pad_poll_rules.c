/* When the loop calls SDL_UpdateJoysticks and wakes for the pads
 * (src/ui/pad_poll_rules.c; review finding UL-1, ADR 0004). */
#include "../test.h"
#include "ui/pad_poll_rules.h"

/* Times here are whole ms: exact. */
#define CHECK_MS(actual, expected) CHECK_NUM((actual), (expected), 1e-9)

static const double windows_rechecks[] = {350, 2100};
static const double linux_rechecks[] = {500};

/* Windows with no pad open: its open pads are all unwatched. */
static bs_pad_poll_in idle(bool source, double now)
{
    return (bs_pad_poll_in){.pads_on = true, .hotplug_source = source, .now_ms = now};
}

/* Runs passes every `step` ms from `from` up to `to` (inclusive) with the
 * same inputs; the time of the first update, or -1. */
static double first_update(bs_pad_poll *p, bs_pad_poll_in in, double from, double to, double step)
{
    for (double t = from; t <= to; t += step) {
        in.now_ms = t;
        if (bs_pad_poll_pass(p, &in))
            return t;
    }
    return -1;
}

/* UL-1: the last pad slept (or none was ever there) and there is no
 * hot-plug source: a pad that connects must still be found, within the
 * backstop's period, and the loop must wake for it. */
static void test_with_no_pad_open_and_no_hotplug_source_the_backstop_finds_new_pads(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(false, 1000);
    CHECK(!bs_pad_poll_pass(&p, &in)); /* enabling the pads just updated them */
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 1000 + BS_PAD_ENUM_POLL_MS);
    CHECK_MS(first_update(&p, in, 1001, 10000, 1), 1000 + BS_PAD_ENUM_POLL_MS);
    /* And on, every period. */
    in.now_ms = 1000 + BS_PAD_ENUM_POLL_MS;
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 1000 + 2 * BS_PAD_ENUM_POLL_MS);
    CHECK_MS(first_update(&p, in, in.now_ms + 1, 20000, 1), 1000 + 2 * BS_PAD_ENUM_POLL_MS);
}

/* With a hot-plug source and no pad open, the loop sleeps: nothing to
 * update, no wake (the idle bar). */
static void test_with_a_hotplug_source_and_no_pad_open_nothing_wakes(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(true, 1000);
    CHECK_MS(first_update(&p, in, 1000, 60000, 10), -1);
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1);
}

/* Windows: WM_DEVICECHANGE wakes the loop; SDL raises its flag 300 ms and
 * 2 s after the message, so the loop looks again at 350 ms and 2.1 s. */
static void test_a_windows_device_change_rechecks_after_sdl_raises_its_flag(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(true, 1000);
    CHECK(!bs_pad_poll_pass(&p, &in));
    bs_pad_poll_hotplug(&p, 1000, windows_rechecks, 2);
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 1350);
    CHECK_MS(first_update(&p, in, 1001, 5000, 1), 1350);
    in.now_ms = 1350;
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 3100);
    CHECK_MS(first_update(&p, in, 1351, 5000, 1), 3100);
    in.now_ms = 3100;
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1); /* then asleep again */
    CHECK_MS(first_update(&p, in, 3101, 60000, 10), -1);
}

/* A late pass still runs a recheck that fell due while it slept. */
static void test_a_late_pass_runs_every_recheck_that_fell_due(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_hotplug(&p, 0, windows_rechecks, 2);
    bs_pad_poll_in in = idle(true, 5000);
    CHECK(bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1);
}

/* A burst of device messages: the last one sets the rechecks. */
static void test_a_later_hotplug_replaces_the_pending_rechecks(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(true, 0);
    bs_pad_poll_hotplug(&p, 0, windows_rechecks, 2);
    bs_pad_poll_hotplug(&p, 200, windows_rechecks, 2);
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 550);
    CHECK_MS(first_update(&p, in, 1, 1000, 1), 550);
    in.now_ms = 550;
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 2300);
}

/* Linux: inotify, one recheck after udev's permissions. */
static void test_a_linux_hotplug_rechecks_once(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(true, 0);
    bs_pad_poll_hotplug(&p, 100, linux_rechecks, 1);
    CHECK_MS(first_update(&p, in, 0, 5000, 1), 600);
    in.now_ms = 600;
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1);
}

/* The delay list ends at a delay <= 0 and at BS_PAD_MAX_RECHECKS. */
static void test_the_delay_list_is_bounded(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    const double three[] = {100, 0, 300};
    bs_pad_poll_hotplug(&p, 0, three, 3);
    CHECK_MS(p.recheck_ms[0], 100);
    CHECK_MS(p.recheck_ms[1], -1);
    const double many[] = {100, 200, 300, 400};
    bs_pad_poll_hotplug(&p, 0, many, 4);
    CHECK_MS(p.recheck_ms[0], 100);
    CHECK_MS(p.recheck_ms[1], 200);
}

/* An open pad no watcher sees (every pad on Windows, HIDAPI on Linux):
 * polled from the first pass, then every BS_PAD_POLL_MS. The backstop is
 * off meanwhile: the poll finds new pads too. */
static void test_an_unwatched_pad_is_polled_at_once_and_then_steadily(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = {.pads_on = true, .open = 1, .unwatched = 1, .now_ms = 1000};
    CHECK(bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 1000 + BS_PAD_POLL_MS);
    CHECK_MS(first_update(&p, in, 1001, 2000, 1), 1000 + BS_PAD_POLL_MS);
    CHECK_MS(p.next_enum_ms, -1);
}

/* The pad sleeps: the poll stops and, with no hot-plug source, the
 * backstop starts from that pass. */
static void test_when_the_last_unwatched_pad_goes_the_backstop_takes_over(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = {.pads_on = true, .open = 1, .unwatched = 1, .now_ms = 0};
    CHECK(bs_pad_poll_pass(&p, &in));
    in = idle(false, 10);
    CHECK(!bs_pad_poll_pass(&p, &in));
    CHECK_MS(p.next_poll_ms, -1);
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 10 + BS_PAD_ENUM_POLL_MS);
}

/* Linux with the watcher up but /dev/input not watched: a watched pad is
 * open, nothing polls, so the backstop still runs (a second pad). */
static void test_watched_pads_without_hotplug_keep_the_backstop(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = {.pads_on = true, .open = 1, .unwatched = 0, .now_ms = 0};
    CHECK(!bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), BS_PAD_ENUM_POLL_MS);
}

/* A hot-plug source that stops working (the watcher's epoll failed)
 * starts the backstop; one that starts working stops it. */
static void test_the_backstop_follows_the_hotplug_source(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(true, 0);
    CHECK(!bs_pad_poll_pass(&p, &in));
    in = idle(false, 100);
    CHECK(!bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 100 + BS_PAD_ENUM_POLL_MS);
    in = idle(true, 200);
    CHECK(!bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1);
}

/* Any update finds what there is: the backstop counts its period again
 * from it. */
static void test_another_update_restarts_the_backstop_period(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(false, 0);
    CHECK(!bs_pad_poll_pass(&p, &in));
    bs_pad_poll_hotplug(&p, 0, linux_rechecks, 1);
    in.now_ms = 500;
    CHECK(bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 500 + BS_PAD_ENUM_POLL_MS);
}

/* Drawing with a pad open reads it every frame; with none, drawing alone
 * updates nothing. */
static void test_drawing_updates_only_when_a_pad_is_open(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = {.pads_on = true, .drawing = true, .hotplug_source = true, .open = 1, .now_ms = 0};
    CHECK(bs_pad_poll_pass(&p, &in));
    in.now_ms = 16;
    CHECK(bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1); /* drawing wakes itself */
    in.open = 0;
    in.now_ms = 32;
    CHECK(!bs_pad_poll_pass(&p, &in));
}

/* Before SDL_INIT_GAMEPAD (or without pads): nothing, and nothing left
 * pending for later. */
static void test_with_pads_off_nothing_runs(void)
{
    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_hotplug(&p, 0, windows_rechecks, 2);
    bs_pad_poll_in in = {.pads_on = false, .drawing = true, .open = 0, .now_ms = 5000};
    CHECK(!bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1);
    in.pads_on = true;
    in.hotplug_source = true;
    in.drawing = false;
    CHECK(!bs_pad_poll_pass(&p, &in));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1);
}

/* Ticket 224: classes a TV and AVR cycling bring and take. */
static const bs_device_class monitor_class = /* GUID_DEVINTERFACE_MONITOR */
    {0xE6F07B5Fu, 0xEE97, 0x4A90, {0xB0, 0x76, 0x33, 0xF5, 0x7B, 0xF4, 0xEA, 0xA7}};
static const bs_device_class audio_class = /* KSCATEGORY_AUDIO */
    {0x6994AD04u, 0x93EF, 0x11D0, {0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96}};
static const bs_device_class audio_endpoint_class = /* DEVINTERFACE_AUDIO_RENDER (MMDevAPI endpoints) */
    {0xE6327CADu, 0xDCEC, 0x4949, {0xAE, 0x8A, 0x99, 0x1E, 0x97, 0x6A, 0x79, 0xD2}};

/* What window_os_win32.c and devices.c do with one WM_DEVICECHANGE on
 * Windows with no pad open: a pad change flags a hot-plug, which the
 * loop's wake turns into rechecks. Whether the loop woke for the pads. */
static bool device_change(bs_pad_poll *p, bs_device_change change, bool is_interface, const bs_device_class *cls,
                          double now)
{
    if (!bs_pad_device_change_is_pad(change, is_interface, cls))
        return false;
    bs_pad_poll_hotplug(p, now, windows_rechecks, 2);
    return true;
}

/* Ticket 224: the Windows PC's exit line said "pads 17" with no pad, after
 * the TV was cycled during a film. A display or audio device arriving or
 * going, or the class-less DBT_DEVNODES_CHANGED, is no pad: no wake for
 * the pads, no rescan, nothing pending. */
static void test_a_display_or_audio_device_change_is_no_pad_and_rescans_nothing(void)
{
    const bs_device_class *classes[] = {&monitor_class, &audio_class, &audio_endpoint_class};
    for (int i = 0; i < 3; i++) {
        CHECK(!bs_pad_device_change_is_pad(BS_DEVICE_ARRIVED, true, classes[i]));
        CHECK(!bs_pad_device_change_is_pad(BS_DEVICE_REMOVED, true, classes[i]));
    }
    CHECK(!bs_pad_device_change_is_pad(BS_DEVICE_NODES_CHANGED, false, NULL));
    CHECK(!bs_pad_device_change_is_pad(BS_DEVICE_OTHER, true, &bs_device_class_hid));
    /* A volume or port (broadcast to every top-level window) isn't an
     * interface, whatever its bytes say. */
    CHECK(!bs_pad_device_change_is_pad(BS_DEVICE_ARRIVED, false, &bs_device_class_hid));

    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(true, 1000);
    CHECK(!bs_pad_poll_pass(&p, &in));
    int woke = 0;
    for (int round = 0; round < 3; round++) /* the TV off and on, three times */
        for (int i = 0; i < 3; i++) {
            woke += device_change(&p, BS_DEVICE_REMOVED, true, classes[i], 1000 + round * 100);
            woke += device_change(&p, BS_DEVICE_ARRIVED, true, classes[i], 1050 + round * 100);
            woke += device_change(&p, BS_DEVICE_NODES_CHANGED, false, NULL, 1060 + round * 100);
        }
    CHECK(woke == 0);
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), -1);
    CHECK_MS(first_update(&p, in, 1001, 10000, 1), -1);
}

/* A HID interface arriving (any pad, XInput's too, comes with one) or
 * going is a hot-plug: the rechecks after SDL's flag follow (tickets 45,
 * 48: a pad plugged in mid-film is still found). */
static void test_a_hid_device_change_is_a_pad_and_rescans(void)
{
    CHECK(bs_pad_device_change_is_pad(BS_DEVICE_ARRIVED, true, &bs_device_class_hid));
    CHECK(bs_pad_device_change_is_pad(BS_DEVICE_REMOVED, true, &bs_device_class_hid));

    bs_pad_poll p;
    bs_pad_poll_init(&p);
    bs_pad_poll_in in = idle(true, 1000);
    CHECK(!bs_pad_poll_pass(&p, &in));
    CHECK(device_change(&p, BS_DEVICE_NODES_CHANGED, false, NULL, 1000) == false);
    CHECK(device_change(&p, BS_DEVICE_ARRIVED, true, &bs_device_class_hid, 1000));
    CHECK_MS(bs_pad_poll_next_ms(&p, &in), 1350);
    CHECK_MS(first_update(&p, in, 1001, 10000, 1), 1350);
    CHECK_MS(first_update(&p, in, 1351, 10000, 1), 3100);
}

int main(void)
{
    RUN(test_with_no_pad_open_and_no_hotplug_source_the_backstop_finds_new_pads);
    RUN(test_with_a_hotplug_source_and_no_pad_open_nothing_wakes);
    RUN(test_a_windows_device_change_rechecks_after_sdl_raises_its_flag);
    RUN(test_a_late_pass_runs_every_recheck_that_fell_due);
    RUN(test_a_later_hotplug_replaces_the_pending_rechecks);
    RUN(test_a_linux_hotplug_rechecks_once);
    RUN(test_the_delay_list_is_bounded);
    RUN(test_an_unwatched_pad_is_polled_at_once_and_then_steadily);
    RUN(test_when_the_last_unwatched_pad_goes_the_backstop_takes_over);
    RUN(test_watched_pads_without_hotplug_keep_the_backstop);
    RUN(test_the_backstop_follows_the_hotplug_source);
    RUN(test_another_update_restarts_the_backstop_period);
    RUN(test_drawing_updates_only_when_a_pad_is_open);
    RUN(test_with_pads_off_nothing_runs);
    RUN(test_a_display_or_audio_device_change_is_no_pad_and_rescans_nothing);
    RUN(test_a_hid_device_change_is_a_pad_and_rescans);
    return test_report();
}
