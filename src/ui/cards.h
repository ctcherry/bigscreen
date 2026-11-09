/*
 * Cards drawn from Screen Model items (see cards.c).
 */
#ifndef BS_UI_CARDS_H
#define BS_UI_CARDS_H

#include "core/screen_model.h"
#include "ui/gfx.h"
#include "ui/screens/painter.h"

#define BS_CARD_RADIUS 12.0f

/* A 2:3 poster card: the title placeholder until the poster is on the GPU,
 * then the poster fading in over it, then the watch marks. Returns when its
 * fade ends (monotonic ms), or -1 when nothing is fading. */
double bs_card_draw_poster(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r);
/* A landscape card (Home's Continue Watching, Next Up and Recently Added
 * Episodes; visual reference home-A-cinematic): the fanart's card variant,
 * else the poster's blurred backdrop variant, fading in over a dark
 * placeholder; a soft shade toward the foot; the clearlogo laid on top
 * toward the upper left (the title as styled text without one, or until
 * the logo arrives); lines[1] ("S2·E5 · Title") along the foot; the
 * "+N more" badge top right; then the watch marks. Returns when its fades
 * end, or -1. */
double bs_card_draw_landscape(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r);
/* The Watched tick (top right) and the Resume Point bar (along the foot). */
void bs_card_draw_marks(const bs_model_item *item, bs_rect r);

#endif
