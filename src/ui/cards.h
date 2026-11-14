/*
 * Cards drawn from Screen Model items (see cards.c).
 */
#ifndef BS_UI_CARDS_H
#define BS_UI_CARDS_H

#include "core/screen_model.h"
#include "ui/gfx.h"
#include "ui/screens/painter.h"
#include "ui/texture_rules.h"

#define BS_CARD_RADIUS 12.0f

/* A 2:3 poster card: the title placeholder until the poster is on the GPU,
 * then the poster fading in over it, then the watch marks. Its art is
 * decoded for `fit`'s box (BS_FIT_CARD for the grids and Home,
 * BS_FIT_SEARCH_CARD for Search's results; art_boxes.h). Returns when its
 * fade ends (monotonic ms), or -1 when nothing is fading. */
double bs_card_draw_poster(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r, bs_fit_kind fit);
/* A landscape card (Home's Continue Watching, Next Up and Recently Added
 * Episodes; visual reference home-A-cinematic): the fanart's card variant,
 * else the poster's blurred backdrop variant, fading in over a dark
 * placeholder; a soft shade toward the foot; the clearlogo laid on top
 * toward the upper left (the title as styled text without one, or until
 * the logo arrives); lines[1] ("S2·E5 · Title") along the foot; the
 * "+N more" badge top right; then the watch marks. Returns when its fades
 * end, or -1. */
double bs_card_draw_landscape(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r);
/* The Watched tick (top right), the Resume Point bar (along the foot) and
 * the can't-play mark (top left, ticket 21). */
void bs_card_draw_marks(const bs_model_item *item, bs_rect r);

/* The can't-play mark (ticket 21): a slashed ring of diameter `d`, the
 * same glyph on cards, Episode rows and the reason line. */
/* Off-white, not a new colour: the interface is near-monochrome with one
 * amber accent (wayfinder 06), and the reason line is "quiet" (wayfinder 18).
 * The glyph carries the meaning. */
#define BS_COLOR_CANT_PLAY ((bs_color){0.94f, 0.92f, 0.88f, 1})
void bs_cant_play_glyph(float cx, float cy, float d, bs_color c);
/* A page's Unplayable reason line: the glyph, then "Can't play · <reason>"
 * in quiet text, starting at `x` on `baseline`. */
void bs_cant_play_line(bs_paint_ctx *ctx, const char *reason, float x, float baseline, float size, float max_w);

#endif
