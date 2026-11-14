/*
 * The loop's side of the worker threads: who wakes it, and what it drains
 * into the core and the renderer when woken (ui.h, "Waking the loop").
 *
 *   - the network thread (platform/http_curl.h): finished HTTP answers go
 *     into the core with bs_core_on_http_response;
 *   - the Artwork Pipeline (platform/artwork.h): finished handles go to the
 *     renderer's texture cache, which looks for their files again;
 *   - the libmpv Player (player_mpv.h): its events go into the core with
 *     bs_core_on_player_event (its render updates are read by the loop);
 *   - the Display port's watcher (platform/display_port.h): the
 *     compositor's applied()/failed() go into the core with
 *     bs_core_on_display_result, and the Display going and coming back
 *     with bs_core_on_display_gone/back (ticket 17), and its mode changed
 *     under us with bs_core_on_display_mode_changed (ticket 241);
 *   - the single instance's raise listener (platform/instance.h): a second
 *     launch's request, which the loop takes itself (raise.h);
 *   - the texture loaders (textures.h) wake the loop themselves; their
 *     results are taken by the next pump or frame.
 *
 * Each wake says which worker it is (BS_WAKE_*, ui.h), and the loop runs
 * only the drains named.
 */
#ifndef BS_UI_WORKERS_H
#define BS_UI_WORKERS_H

#include <stdbool.h>

#include "core/core.h"
#include "ui/renderer.h"
#include "ui/ui.h"

/* Points the workers' wake functions at bs_ui_wake, each with its bit. */
void bs_workers_start(const bs_ui_options *options);
/* Unhooks them (the workers themselves are stopped by their owners). */
void bs_workers_stop(const bs_ui_options *options);
/* A loop turn begins (once per pass, with a core): the HTTP answers
 * delivered in it are capped at BS_HTTP_ANSWERS_PER_TURN (finding X-3),
 * and if answers wait the loop is woken so the next ones come next turn. */
void bs_workers_turn(void);
/* Runs the one drain `source` names (BS_WAKE_HTTP, _FS, _ART, _PLAYER or
 * _DISPLAY, ui.h; anything else does nothing and returns false). True when
 * a frame is due because of it: only art that the last frame asked for
 * (bs_renderer_art_ready). What the core took shows as the Screen Model's
 * revision, which the loop reads every pass. The loop times each drain
 * apart (loop_slow.h). */
bool bs_workers_drain(bs_core *core, bs_renderer *renderer, const bs_ui_options *options, unsigned source);

#endif
