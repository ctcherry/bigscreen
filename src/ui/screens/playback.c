/*
 * The playback screen's painter. While the video shows (model->playback
 * .video) the loop has already rendered the Player's picture into the
 * framebuffer and the renderer neither clears it nor draws the rail, so
 * this draws only what goes over the picture:
 *   - the hold screen while the file loads and the display switches, and
 *     its fade into the video (ui/playback_hold.c, ticket 10);
 *   - the Playback Overlay, the mini progress bar and the burn-in dim
 *     (ui/playback_overlay.c, ticket 12);
 *   - the Info Panel (ui/info_panel.c);
 *   - Auto-play's Next Episode prompt over the video and its end screens
 *     over the Series' dimmed fanart (ui/playback_prompt.c, ticket 14).
 * A failure shows the Playback message centred on the background, with
 * how to go back; a slow Media Share, "Waiting for the Media Share…"
 * (ticket 21).
 */
#include <stdlib.h>

#include "core/util.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/info_panel.h"
#include "ui/playback_hold.h"
#include "ui/playback_overlay.h"
#include "ui/playback_prompt.h"
#include "ui/screens/painter.h"

typedef struct playback_paint {
    bs_playback_hold hold;      /* ticket 10 */
    bs_overlay_paint overlay;   /* ticket 12 */
    bs_prompt_paint prompt;     /* ticket 14 */
    bool waiting;               /* ticket 21: "Waiting for the Media Share…" */
    double wait_t0;
} playback_paint;

static void *create(void)
{
    playback_paint *p = bs_xcalloc(1, sizeof *p);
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
    if (m->playback.waiting && !p->waiting)
        p->wait_t0 = now;
    p->waiting = m->playback.waiting;
}

static double animations_end(const void *state, double now)
{
    const playback_paint *p = state;
    double hold_end = bs_playback_hold_animations_end(&p->hold, now);
    double overlay_end = bs_overlay_paint_animations_end(&p->overlay, now);
    double prompt_end = bs_prompt_paint_animations_end(&p->prompt, now);
    double end = hold_end > overlay_end ? hold_end : overlay_end;
    if (p->waiting && end < now + 1)
        end = now + 1; /* the spinner turns while it waits (ticket 21) */
    return prompt_end > end ? prompt_end : end;
}

/* The Playback message (wayfinder 18): "Couldn't play Dune" / "Playback
 * stopped", the reason's one sentence, a quieter detail line (the path,
 * the --check --files hint, mpv's message), and how to go back. */
static void draw_message(const bs_model_playback *p, bs_paint_ctx *ctx)
{
    const char *heading = p->heading ? p->heading : p->title ? p->title : "";
    float width = 1400, x = (BS_CANVAS_W - width) / 2;
    bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, 56, x, 440, width, 64, 1, BS_ALIGN_CENTER, heading,
                         BS_COLOR_TEXT_DIM);
    const char *message = p->message ? p->message : "";
    bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, 44, x, 540, width, 60, 3, BS_ALIGN_CENTER, message,
                         BS_COLOR_TEXT);
    if (p->detail)
        bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, 32, x - 100, 680, width + 200, 42, 2, BS_ALIGN_CENTER,
                             p->detail, BS_COLOR_TEXT_DIM);
    const char *hint = "Press OK or Back to return";
    float hw = bs_text_width(ctx->text, BS_FONT_REGULAR, 32, hint);
    bs_text_draw(ctx->text, BS_FONT_REGULAR, 32, (BS_CANVAS_W - hw) / 2, 820, hint, BS_COLOR_TEXT_DIM);
}

#define WAITING_TEXT "Waiting for the Media Share\xe2\x80\xa6"

/* Ticket 21: the Media Share is slow to answer. On the hold screen, the
 * words under its spinner; over the video, a spinner and the words on a
 * dark pill over the last frame. */
static void draw_waiting(const playback_paint *p, const bs_model_playback *pb, bs_paint_ctx *ctx)
{
    float size = 34, tw = bs_text_width(ctx->text, BS_FONT_MEDIUM, size, WAITING_TEXT);
    if (pb->phase == BS_PLAYBACK_STARTING || pb->phase == BS_PLAYBACK_HOLD) {
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, size, (BS_CANVAS_W - tw) / 2, 940, WAITING_TEXT, BS_COLOR_TEXT_DIM);
        return;
    }
    float r = 22, gap = 28, pad = 40, h = 104;
    float w = 2 * r + gap + tw + 2 * pad, x = (BS_CANVAS_W - w) / 2, y = (BS_CANVAS_H - h) / 2;
    bs_color bg = {0.03f, 0.03f, 0.04f, 0.78f};
    bs_gfx_rrect((bs_rect){x, y, w, h}, h / 2, bg, bg);
    bs_spinner_draw(x + pad + r, y + h / 2, r, p->wait_t0, ctx->now_ms);
    bs_text_draw(ctx->text, BS_FONT_MEDIUM, size, x + pad + 2 * r + gap, y + h / 2 + size * 0.36f, WAITING_TEXT,
                 BS_COLOR_TEXT);
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    playback_paint *p = state;
    if (m->playback.phase == BS_PLAYBACK_MESSAGE) {
        draw_message(&m->playback, ctx);
        return;
    }
    if (m->playback.waiting && m->playback.phase != BS_PLAYBACK_END) {
        bs_playback_hold_draw(&p->hold, ctx);
        bs_overlay_paint_draw(&p->overlay, m, ctx);
        bs_info_panel_draw(&m->playback, ctx); /* the cache, while the Media Share is slow */
        draw_waiting(p, &m->playback, ctx);
        return;
    }
    if (m->playback.phase == BS_PLAYBACK_END) {
        bs_prompt_paint_draw(&p->prompt, m, ctx); /* an end screen (ticket 14) */
        return;
    }
    bs_playback_hold_draw(&p->hold, ctx);
    bs_overlay_paint_draw(&p->overlay, m, ctx);
    bs_info_panel_draw(&m->playback, ctx);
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
