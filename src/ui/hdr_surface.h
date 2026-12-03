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
 * All calls on the loop's thread. A file's description is made once, at
 * its first frame (one round trip); the loop then sets the tag frame by
 * frame, on exactly the frames that carry PQ (bs_hdr_surface_show_pq,
 * before the swap), so no frame goes out under the wrong tag.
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

/* Has the compositor make the PQ/BT.2020 description with this metadata
 * (a round trip; nothing if it is the description already made). The tag
 * itself is bs_hdr_surface_show_pq's. */
void bs_hdr_surface_describe(bs_hdr_surface *s, const bs_hdr_meta *meta);
/* The description is made and can be shown: 1; still being made: 0;
 * refused, or none asked: -1. */
int bs_hdr_surface_ready(bs_hdr_surface *s);
/* Tags the surface with the description (true) or the compositor's default,
 * sRGB (false), from the next commit; nothing if it already is. True with
 * no ready description tags nothing. Returns whether it is tagged PQ. */
bool bs_hdr_surface_show_pq(bs_hdr_surface *s, bool pq);

#endif
