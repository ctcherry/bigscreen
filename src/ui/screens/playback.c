/*
 * The playback screen's painter. While the video shows (model->playback
 * .video) the loop has already rendered the Player's picture into the
 * framebuffer and the renderer neither clears it nor draws the rail, so
 * this draws only what goes over the picture:
 *   - the hold screen while the file loads and the display switches, and
 *     its fade into the video (ui/playback_hold.c, ticket 10);
 *   - the Playback Overlay, the mini progress bar and the burn-in dim
 *     (ui/playback_overlay.c, ticket 12);
 *   - Auto-play's Next Episode prompt over the video and its end screens
 *     over the Series' dimmed fanart (ui/playback_prompt.c, ticket 14).
 * A start failure shows its one sentence centred on the background, with
 * how to go back.
 */
#include <stdlib.h>

#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/playback_hold.h"
#include "ui/playback_overlay.h"
#include "ui/playback_prompt.h"
#include "ui/screens/painter.h"

typedef struct playback_paint {
    bs_playback_hold hold;      /* ticket 10 */
    bs_overlay_paint overlay;   /* ticket 12 */
    bs_prompt_paint prompt;     /* ticket 14 */
} playback_paint;

static void *create(void)
{
    playback_paint *p = calloc(1, sizeof *p);
    if (p) {
        bs_playback_hold_init(&p->hold);
        bs_overlay_paint_reset(&p->overlay);
        bs_prompt_paint_init(&p->prompt);
    }
    return p;
}

static void destroy(void *state)
{
    playback_paint *p = state;
    if (p) {
        bs_playback_hold_clear(&p->hold);
        bs_prompt_paint_clear(&p->prompt);
    }
    free(p);
}

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    playback_paint *p = state;
    bs_playback_hold_update(&p->hold, m, now, entered);
    if (entered)
        bs_overlay_paint_reset(&p->overlay);
    bs_overlay_paint_update(&p->overlay, m, now);
    bs_prompt_paint_update(&p->prompt, m, now);
}

static double animations_end(const void *state, double now)
{
    const playback_paint *p = state;
    double hold_end = bs_playback_hold_animations_end(&p->hold, now);
    double overlay_end = bs_overlay_paint_animations_end(&p->overlay, now);
    double prompt_end = bs_prompt_paint_animations_end(&p->prompt, now);
    double end = hold_end > overlay_end ? hold_end : overlay_end;
    return prompt_end > end ? prompt_end : end;
}

static void draw_message(const bs_model_playback *p, bs_paint_ctx *ctx)
{
    const char *title = p->title ? p->title : "";
    float tw = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, 64, title);
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, 64, (BS_CANVAS_W - tw) / 2, 470, title, BS_COLOR_TEXT_DIM);
    const char *message = p->message ? p->message : "";
    float width = 1400;
    bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, 44, (BS_CANVAS_W - width) / 2, 560, width, 60, 2,
                         BS_ALIGN_CENTER, message, BS_COLOR_TEXT);
    const char *hint = "Press Back to return";
    float hw = bs_text_width(ctx->text, BS_FONT_REGULAR, 32, hint);
    bs_text_draw(ctx->text, BS_FONT_REGULAR, 32, (BS_CANVAS_W - hw) / 2, 700, hint, BS_COLOR_TEXT_DIM);
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    playback_paint *p = state;
    if (m->playback.phase == BS_PLAYBACK_MESSAGE) {
        draw_message(&m->playback, ctx);
        return;
    }
    if (m->playback.phase == BS_PLAYBACK_END) {
        bs_prompt_paint_draw(&p->prompt, m, ctx); /* an end screen (ticket 14) */
        return;
    }
    bs_playback_hold_draw(&p->hold, ctx);
    bs_overlay_paint_draw(&p->overlay, m, ctx);
    bs_prompt_paint_draw(&p->prompt, m, ctx);
}

const bs_painter bs_painter_playback = {
    .name = "playback",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
