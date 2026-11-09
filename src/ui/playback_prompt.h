/*
 * Auto-play's drawing (ticket 14), a member of the playback painter beside
 * the hold screen and the Playback Overlay:
 *   - the Next Episode prompt (model->playback.prompt): a card in the
 *     bottom-right corner over the video, "Next episode" above the
 *     Episode's "S2·E6 · Title", the seconds left and a bar running down
 *     with them (still while paused), and what OK and Back do. It moves up
 *     above the progress bar while the overlay shows;
 *   - the end screens (BS_PLAYBACK_END): the Series' fanart backdrop,
 *     dimmed, with the heading ("End of Season 2", "S2·E6 missing", "Still
 *     watching?") centred and either the focused amber "Play S3·E1" button
 *     or "Press Back to return".
 * The prompt fades in and out (a presentation tween, ADR 0010); when it
 * shows and the countdown are the core's.
 */
#ifndef BS_UI_PLAYBACK_PROMPT_H
#define BS_UI_PLAYBACK_PROMPT_H

#include <stdbool.h>

#include "ui/backdrop.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

typedef struct bs_prompt_paint {
    bs_tween shown;      /* 0..1: the prompt card */
    bs_tween lift;       /* 0..1: raised above the overlay's bar */
    bs_backdrop backdrop; /* the end screens' fanart */
    bool end;            /* an end screen was showing at the last update */
    bool seen;
} bs_prompt_paint;

void bs_prompt_paint_init(bs_prompt_paint *o);
void bs_prompt_paint_clear(bs_prompt_paint *o);
void bs_prompt_paint_update(bs_prompt_paint *o, const bs_screen_model *m, double now_ms);
/* The end screens draw under everything else; the prompt over the video. */
void bs_prompt_paint_draw(bs_prompt_paint *o, const bs_screen_model *m, bs_paint_ctx *ctx);
double bs_prompt_paint_animations_end(const bs_prompt_paint *o, double now_ms);

#endif
