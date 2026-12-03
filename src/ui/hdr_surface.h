/*
 * The window's colour tag for HDR output (.scratch/hdr-output, ticket 01).
 *
 * Linux (hdr_surface_wayland.c): wp_color_management_v1. SDL binds
 * wp_color_manager_v1 only for its surface feedback (the desktop's HDR
 * state) and never calls get_surface, nor does Mesa's EGL, so this module
 * makes the surface's one wp_color_management_surface_v1 itself, on a
 * queue of its own. An HDR10 frame's surface carries a parametric image
 * description: PQ, BT.2020 primaries, and the file's mastering display and
 * MaxCLL/MaxFALL; an SDR one carries none (the compositor's sRGB default).
 * Elsewhere (hdr_surface_none.c, Windows and X11): none can be made.
 *
 * All calls on the loop's thread. Nothing blocks: the compositor's answer
 * (the description ready, or failed) is read by bs_hdr_surface_pump, which
 * the loop calls before each frame it draws, and the tag takes effect at the
 * swap after that.
 */
#ifndef BS_UI_HDR_SURFACE_H
#define BS_UI_HDR_SURFACE_H

#include <SDL3/SDL.h>
#include <stdbool.h>

#include "ui/hdr_rules.h"

typedef struct bs_hdr_surface bs_hdr_surface;

/* NULL (and a log line saying why) when the window can't be tagged PQ/BT.2020:
 * not Wayland, no wp_color_manager_v1, or it lacks parametric descriptions,
 * PQ, BT.2020 or the mastering metadata. */
bs_hdr_surface *bs_hdr_surface_create(SDL_Window *window);
void bs_hdr_surface_destroy(bs_hdr_surface *s);

/* Tag the surface PQ/BT.2020 with this metadata (asked now, in effect once
 * the compositor has made the description). */
void bs_hdr_surface_set_pq(bs_hdr_surface *s, const bs_hdr_meta *meta);
/* Back to the compositor's default (sRGB). */
void bs_hdr_surface_set_sdr(bs_hdr_surface *s);
/* Reads the compositor's answers: 1 when the surface is tagged PQ now, 0
 * while the description is still being made, -1 when it isn't tagged PQ
 * (SDR, or the compositor refused the description). */
int bs_hdr_surface_pump(bs_hdr_surface *s);

#endif
