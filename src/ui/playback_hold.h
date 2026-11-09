/*
 * The hold screen (ticket 10; story 89), drawn by the playback painter
 * (screens/playback.c) while a file loads and while the display switches
 * and the TV/AVR re-locks (BS_PLAYBACK_STARTING and BS_PLAYBACK_HOLD): the
 * Title's fanart backdrop (backdrop.h), dimmed further, its clearlogo in
 * the middle and a small, quiet spinner below. No text. It covers the
 * paused first frame mpv has already drawn underneath.
 *
 * When audio and video start, it fades to black and the black fades into
 * the video (BS_HOLD_FADE_OUT_MS, then BS_HOLD_FADE_IN_MS): a presentation
 * tween (ADR 0010), reported through bs_playback_hold_animations_end.
 * Main thread only.
 */
#ifndef BS_UI_PLAYBACK_HOLD_H
#define BS_UI_PLAYBACK_HOLD_H

#include <stdbool.h>

#include "ui/backdrop.h"
#include "ui/screens/painter.h"

#define BS_HOLD_FADE_OUT_MS 250.0
#define BS_HOLD_FADE_IN_MS 250.0

typedef struct bs_playback_hold {
    bs_backdrop backdrop;
    char *logo;     /* clearlogo handle; NULL = none */
    bool shown;     /* the hold screen is up, or fading out */
    double fade_t0; /* when audio and video started; < 0 = not fading */
    double spin_t0;
} bs_playback_hold;

void bs_playback_hold_init(bs_playback_hold *h);
void bs_playback_hold_clear(bs_playback_hold *h);
/* A new model revision (the painter's update). */
void bs_playback_hold_update(bs_playback_hold *h, const bs_screen_model *m, double now_ms, bool entered);
void bs_playback_hold_draw(bs_playback_hold *h, bs_paint_ctx *ctx);
double bs_playback_hold_animations_end(const bs_playback_hold *h, double now_ms);

/* The hold screen's quiet spinner, anywhere (ticket 21's "Waiting for the
 * Media Share…" over the last frame): centred on cx, cy, turning from
 * t0_ms. It keeps turning while drawn, so the caller reports an animation. */
void bs_spinner_draw(float cx, float cy, float radius, double t0_ms, double now_ms);

#endif
