/*
 * The Display port (core/ports.h): the shared Display restore policy
 * (ADR 0011, ADR 0012), written once over the per-OS Display backend in
 * display/display_os.h (Wayland on Linux, Win32 on Windows). No Wayland or
 * OS calls here.
 *
 * The backend reaches the loop only through a wake: its watcher calls the
 * wake function (bs_ui_wake) when something arrives, and the loop drains
 * the answer queue (bs_display_adapter_drain, from workers.c).
 *
 * The marker (display/marker.h, ADR 0006) is kept here, the same on every
 * OS:
 *   - request_mode writes the Display's name and its current mode to it
 *     first, unless a marker is already there (it holds the mode from
 *     before the first switch, which is what the restore must reach); a
 *     write that fails refuses the switch, so the desktop is never left at
 *     24 Hz with no record;
 *   - restore_mode deletes it once applied (and a switch that failed
 *     deletes the marker it had just written);
 *   - bs_display_adapter_create restores a leftover one (the next-start
 *     backstop, display/backstop.h: the supervisor was killed, or the
 *     power went), and settle and destroy put back whatever is still
 *     switched, so a normal exit never leaves one behind.
 *
 * The Display is the one named by `output` (dev: $BIGSCREEN_OUTPUT), else
 * the backend's default: on Linux the only enabled output, else the
 * primary; on Windows the one the window is on, else the primary. Once
 * found, its name sticks: while it is gone the adapter doesn't switch
 * another one in its place (ticket 17). It moves only when the loop says
 * the window moved (bs_display_adapter_follow_default) and nothing is
 * switched. Main thread only, apart from the open beside the window
 * (bs_display_adapter_create_beside).
 *
 * Display loss (ticket 17): the backend's gone/back events for that
 * Display are delivered by the drain, in order with the answers. The
 * port's `forget` drops the request in flight (a late answer is then
 * dropped here; the core also forgets one unanswered for 10 s), and `backstop` runs the next-start backstop against the
 * marker when the Display comes back.
 *
 * No answer, and a lost connection (DC-6, ADR 0006's amendment): a request
 * with no answer 12 s after it was asked (after the core's 10 s hold) is
 * decided from the Display's mode: at the mode asked for it counts as
 * applied, else as failed; no answer never deletes a marker a switch wrote.
 * The backend's watcher is asked for a wake at that deadline. When the
 * backend's connection is lost the adapter opens a new one, once per run,
 * on the loop thread; a second loss ends refresh-rate switching until the
 * next start.
 */
#ifndef BS_PLATFORM_DISPLAY_PORT_H
#define BS_PLATFORM_DISPLAY_PORT_H

#include <stdbool.h>
#include <stddef.h>

#include "core/ports.h"

typedef struct bs_display_adapter bs_display_adapter;

/* Connects (never fails: with no compositor, or one that can't switch,
 * current_mode answers false), then restores a leftover marker in
 * `cache_dir`, waiting up to a few seconds for the compositor. */
bs_display_adapter *bs_display_adapter_create(const char *cache_dir, const char *output);
/* As bs_display_adapter_create, but off the caller's critical path (the
 * cold start, ticket 27): without a leftover marker the open (backend,
 * Display reads, backstop) runs on a helper thread while the window
 * starts, and the first call below that needs the adapter joins it, so
 * the helper and the caller never use it at the same time. The loop's
 * first such call (bs_display_adapter_set_wake, from bs_workers_start) comes
 * before the first frame, so before any input, Play or switch. With a
 * marker (or an unreadable one) the open runs here, as before: the
 * Display is put back before the window opens on it. */
bs_display_adapter *bs_display_adapter_create_beside(const char *cache_dir, const char *output);
/* create_beside's choice: true to open on the helper thread. marker_err is
 * what reading the marker gave (ENOENT: none); beside is
 * BIGSCREEN_EXP_DISPLAY_BESIDE (on by default; off opens first, as
 * before). */
bool bs_display_adapter_open_beside(int marker_err, bool beside);
/* The first two steps of destroy: waits for an answer in flight and puts
 * back a mode still switched. A switch with no answer by the timeout keeps
 * its marker. The quit path calls it before letting go of the lock
 * (ticket 28); it acts once, and later calls (destroy's too) leave the
 * marker alone, since a newer instance may own it by then (ADR 0006). */
void bs_display_adapter_settle(bs_display_adapter *a);
/* When the helper thread that opened the adapter beside the window
 * finished, on the loop's clock (osfile/mono.h, in ms); -1 when it
 * opened on the caller's thread (a marker, BIGSCREEN_EXP_DISPLAY_BESIDE=0,
 * no thread) or for NULL. Joins the helper first, like every entry point;
 * the bench's cold start asks it once the loop has (ticket 86). */
double bs_display_adapter_opened_at_ms(bs_display_adapter *a);
/* Settles, if nothing has yet (an early exit that never reached the quit
 * path), then disconnects. */
void bs_display_adapter_destroy(bs_display_adapter *a);
const bs_display_port *bs_display_adapter_port(bs_display_adapter *a);

/* Starts (or with NULL stops) the watcher thread that calls `wake` when
 * the compositor has sent something. */
void bs_display_adapter_set_wake(bs_display_adapter *a, void (*wake)(void));
/* The loop's section timing (ticket 228, ui/loop_slow.h): `enter` and
 * `leave` are called around each request to the backend for a switch or a
 * put-back (a leftover marker's too), on the thread that asks. On Windows that call is
 * ChangeDisplaySettingsExW, synchronous (about 1 s through an AVR), so the
 * loop names it as its own section instead of the drain or event it ran
 * in; on Wayland the call only sends the request. A WM_ENDSESSION inside
 * it can ask a put-back in turn, so the calls may nest. NULL hooks: none.
 * NULL adapter is fine. */
void bs_display_adapter_set_timing(bs_display_adapter *a, void (*enter)(void *ctx), void (*leave)(void *ctx),
                                   void *ctx);
/* The loop saw one of SDL's display events (ticket 18): the backend reads
 * its Displays again where it can't watch them itself (Windows), and
 * queues any gone or back for the drain. The adapter reads its Display's
 * mode too, and wakes the loop when it changed under us (ticket 241, the
 * drain's `moved`). NULL is fine. */
void bs_display_adapter_displays_changed(bs_display_adapter *a);
/* The backend's default Display may have changed (Windows: the window is
 * on another one, ui/display_target.h): makes it the adapter's Display,
 * unless `output` names one, a switch is in flight or recorded (the
 * marker: the restore must reach the Display switched), or the adapter's
 * Display is gone (its name sticks until it is back, ticket 17). NULL is
 * fine. */
void bs_display_adapter_follow_default(bs_display_adapter *a);
/* How many switches and put-backs the drain has delivered as applied: the
 * loop checks the window is still fullscreen when it moves (ticket 34).
 * 0 for NULL. */
unsigned bs_display_adapter_applied(const bs_display_adapter *a);
/* Reads what arrived and delivers each answer (applied or failed), in the
 * order asked, and the Display going and coming back (`change`, may be
 * NULL), in order with them. Then (ticket 241) `moved` (may be NULL): the
 * Display stayed but its mode is not the one last seen, and no request of
 * ours was in flight (ours are answered, and their answers update the mode
 * seen; a Display that comes back only has its mode remembered). On
 * Wayland the pump reads the outputs' modes; on Windows
 * bs_display_adapter_displays_changed reads them and wakes the loop.
 * Returns how many were delivered. */
size_t bs_display_adapter_drain(bs_display_adapter *a, void (*deliver)(void *ctx, bool applied),
                                void (*change)(void *ctx, bool back, const char *display),
                                void (*moved)(void *ctx, const char *display, const bs_display_mode *mode),
                                void *ctx);

/* Tests: the adapter's clock for the deadline on a request in flight,
 * monotonic ms. NULL = the real one. */
extern double (*bs_display_adapter_clock_hook)(void);

/* Tests: this boot's id for the refresh-switch count (platform/
 * refresh_count.h, ticket 261), in place of the OS's: NULL or "" from it
 * turns the count off. NULL = the OS's. */
extern const char *(*bs_display_adapter_boot_id_hook)(void);

#endif
