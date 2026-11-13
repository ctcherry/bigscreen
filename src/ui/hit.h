/*
 * Mouse hit-testing (ticket 23). While drawing a frame, the painters and
 * the rail report where each focusable item went, in canvas units; the
 * loop then maps the pointer to the (section, item) under it and hands it
 * to the core (bs_core_on_mouse). The list is the last frame's, so it is
 * always what the Household sees.
 *
 * Pure (no SDL or GL), like grid_layout.h: tests/ui/ checks it directly.
 * One list per process, as gfx.c's batch is.
 */
#ifndef BS_UI_HIT_H
#define BS_UI_HIT_H

#include <stdbool.h>
#include <stdint.h>

#include "core/core.h"
#include "core/screen_model.h"
#include "ui/grid_layout.h"

/* A new frame drawn from the model at `revision`: forget the last one's
 * rects (and lift the clip). */
void bs_hits_begin(uint64_t revision);
/* The clip the items reported next are drawn under (US-7): each rect is
 * cut to it, so a card half hidden by a clip cannot be found where it is
 * not drawn (over the grid's Sort and Unwatched buttons, say). Set beside
 * each bs_gfx_clip call, with the same rect; NULL lifts it. */
void bs_hit_clip(const bs_rect *r);
/* Item `item` of section `section` (an element of model->sections or of
 * model->overlay.sections: the layer follows from the pointer) was drawn
 * at `r`. Later rects win where they overlap. */
void bs_hit_item(const bs_screen_model *model, const bs_model_section *section, int item, bs_rect r);
/* Rail entry `entry` was drawn at `r`. */
void bs_hit_rail(int entry, bs_rect r);
/* Whatever is under the canvas point (x, y); section BS_TARGET_NONE when
 * nothing is. While an overlay is up only its own items count.
 * `revision` is the core's model revision now (US-14): the rects are
 * indexes into the model they were drawn from, so when the core has
 * rebuilt it since, nothing is found (the next frame, at most a vsync
 * away, brings rects for the new one). */
bs_pointer_target bs_hits_find(float x, float y, bool overlay_active, uint64_t revision);
/* Windows ticket 47: the row `section` (of model->sections) has an edge
 * zone (dir -1 left, +1 right) at `r`; a step there brings card `item`
 * into view. bs_hits_find looks through zones to the cards beneath (a click
 * there still clicks the card); bs_hits_find_edge gives the zone when it is
 * the topmost thing under the point (not while an overlay is up). */
void bs_hit_edge(const bs_screen_model *model, const bs_model_section *section, int dir, int item, bs_rect r);
bs_pointer_edge bs_hits_find_edge(float x, float y, bool overlay_active, uint64_t revision);

/* A framebuffer pixel to the canvas (the inverse of bs_view_fit). */
void bs_view_to_canvas(bs_view view, float px, float py, float *x, float *y);

#endif
