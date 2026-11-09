/*
 * The Display port (core/ports.h) over the Wayland library in src/display/.
 *
 * It has its own wl_display connection, not SDL's, so it works the same
 * before the window exists and needs nothing from the loop but a wake: a
 * small thread polls the connection's fd and calls the wake function
 * (bs_ui_wake) when something arrives, then waits until the loop has
 * drained it (bs_display_adapter_drain, from workers.c), so it never spins
 * on unread data.
 *
 * The marker (display/marker.h, ADR 0006) is kept here:
 *   - request_mode writes the current mode to it first, unless a marker is
 *     already there (it holds the mode from before the first switch, which
 *     is what the restore must reach); a write that fails refuses the
 *     switch, so the desktop is never left at 24 Hz with no record;
 *   - restore_mode deletes it once applied (and a switch that failed
 *     deletes the marker it had just written);
 *   - bs_display_adapter_create restores a leftover one (the supervisor
 *     was killed, or the power went), and destroy puts back whatever is
 *     still switched, so a normal exit never leaves one behind.
 *
 * The output is the one named by `output` (dev: $BIGSCREEN_OUTPUT), else
 * the library's default: the only enabled output, else the primary.
 * Main thread only, except the watcher.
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
/* The first two steps of destroy, repeatable: waits for an answer in
 * flight and puts back a mode still switched. The quit path calls it before
 * telling the Supervisor "closing" (ticket 28). */
void bs_display_adapter_settle(bs_display_adapter *a);
/* Waits for an answer still in flight, puts back a mode still switched
 * (from the marker), and disconnects. */
void bs_display_adapter_destroy(bs_display_adapter *a);
const bs_display_port *bs_display_adapter_port(bs_display_adapter *a);

/* Starts (or with NULL stops) the watcher thread that calls `wake` when
 * the compositor has sent something. */
void bs_display_adapter_set_wake(bs_display_adapter *a, void (*wake)(void));
/* Reads what arrived and delivers each answer (applied or failed), in the
 * order asked. Returns how many. */
size_t bs_display_adapter_drain(bs_display_adapter *a, void (*deliver)(void *ctx, bool applied), void *ctx);

#endif
