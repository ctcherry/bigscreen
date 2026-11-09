/*
 * Frame pacing (ADR 0004 and its amendment).
 *
 * On Wayland bigscreen paces from its own wl_surface.frame callback: swap
 * interval 0, a frame callback requested on a private event queue before
 * each swap, and no new frame until it is answered. Elsewhere (X11,
 * gamescope) it is swap interval 1 and the pacer does nothing.
 *
 * The stall rule (no answer within 100 ms: stop drawing, poll every 250 ms)
 * is applied by the loop with bs_pacer_wait.
 */
#ifndef BS_UI_PACER_H
#define BS_UI_PACER_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#define BS_PACE_STALL_MS 100.0
#define BS_PACE_STALLED_POLL_MS 250.0

typedef struct bs_pacer bs_pacer;

/* Picks the mode from SDL's video driver and sets the swap interval. Needs
 * the window's GL context current. */
bs_pacer *bs_pacer_create(SDL_Window *window);
void bs_pacer_destroy(bs_pacer *p);

/* True when bigscreen owns the frame callback (Wayland). */
bool bs_pacer_owns_frames(const bs_pacer *p);
/* Call right before SDL_GL_SwapWindow: requests the next frame callback. */
void bs_pacer_before_swap(bs_pacer *p, double now_ms);
/* A requested callback hasn't been answered yet. */
bool bs_pacer_pending(const bs_pacer *p);
/* When the pending callback was requested. */
double bs_pacer_requested_ms(const bs_pacer *p);
/* Waits until the callback is answered or the monotonic deadline passes
 * (a deadline in the past just polls). True once answered. */
bool bs_pacer_wait(bs_pacer *p, double deadline_ms);

#endif
