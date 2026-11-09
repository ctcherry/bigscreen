/*
 * The Playback Overlay over the video (ticket 12), drawn by the playback
 * painter from model->playback: the title at the top; at the bottom the
 * chaptered amber progress bar with the elapsed and remaining time and
 * "Ends at 10:42" (local time, formatted here), and the overlay's BUTTONS
 * section (Play/Pause filled amber, the others dark, the focus ring
 * sliding between them). Also, with the overlay hidden, the mini progress
 * bar after a seek or while scrubbing, the preview marker with its time
 * above it, and the burn-in dim (the picture at ~30%).
 *
 * The overlay and the dim fade in and out (presentation tweens, ADR 0010);
 * when they show is the core's decision.
 */
#ifndef BS_UI_PLAYBACK_OVERLAY_H
#define BS_UI_PLAYBACK_OVERLAY_H

#include <stdbool.h>

#include "ui/screens/painter.h"
#include "ui/tween.h"

typedef struct bs_overlay_paint {
    bs_tween shown;  /* 0..1: the full overlay */
    bs_tween mini;   /* 0..1: the mini progress bar */
    bs_tween dim;    /* 0..1: the burn-in dim */
    bs_tween ring_x, ring_w;
    int focus;       /* the focused button last drawn; -1 = none */
    bool snap;       /* the next draw puts the ring in place without sliding */
    bool seen;       /* had a model since playback started */
} bs_overlay_paint;

void bs_overlay_paint_reset(bs_overlay_paint *o);
void bs_overlay_paint_update(bs_overlay_paint *o, const bs_screen_model *m, double now_ms);
void bs_overlay_paint_draw(bs_overlay_paint *o, const bs_screen_model *m, bs_paint_ctx *ctx);
double bs_overlay_paint_animations_end(const bs_overlay_paint *o, double now_ms);

#endif
