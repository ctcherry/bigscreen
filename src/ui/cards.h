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
/* The Watched tick (top right) and the Resume Point bar (along the foot). */
void bs_card_draw_marks(const bs_model_item *item, bs_rect r);

#endif
