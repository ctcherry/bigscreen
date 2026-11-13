/*
 * The rail as drawn: chrome over every section (visual reference
 * A-movies-grid), not a screen painter. Icons only while collapsed, with a
 * short accent bar at the current section; it opens into a drawer with
 * labels and an accent focus ring while the Screen Model says it has focus.
 * On the focused current row the bar shortens to sit inside the ring's
 * straight left side (rail_layout.h, ticket 69).
 * Opening, closing and the ring's slide are presentation tweens (ADR 0010).
 *
 * Icons are drawn from line segments (gfx.h), so there are no image assets
 * and no third-party icon licences. They follow the Lucide outline style.
 */
#ifndef BS_UI_RAIL_H
#define BS_UI_RAIL_H

#include "core/screen_model.h"
#include "ui/text.h"

#define BS_RAIL_EXPAND_MS 180.0

typedef struct bs_rail_paint bs_rail_paint;

bs_rail_paint *bs_rail_paint_create(void);
void bs_rail_paint_destroy(bs_rail_paint *p);
/* A new model revision: starts the tweens the change implies. */
void bs_rail_paint_update(bs_rail_paint *p, const bs_screen_model *model, double now_ms);
void bs_rail_paint_draw(bs_rail_paint *p, const bs_screen_model *model, bs_text *text, double now_ms);
/* The open drawer's solid panel, which hides what's beneath it (for
 * bs_gfx_set_occluder). false = closed. */
bool bs_rail_paint_panel(const bs_rail_paint *p, double now_ms, bs_rect *panel);
/* Monotonic ms when its running animations end, or -1. */
double bs_rail_paint_animations_end(const bs_rail_paint *p, double now_ms);

#endif
