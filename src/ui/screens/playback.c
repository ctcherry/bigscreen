/*
 * The playback screen's painter. While the video shows (model->playback
 * .video) the loop has already rendered the Player's picture into the
 * framebuffer and the renderer neither clears it nor draws the rail, so
 * this draws only what goes over the picture: nothing yet (the Playback
 * Overlay is ticket 12). A start failure shows its one sentence centred on
 * the background, with how to go back.
 */
#include <stdlib.h>

#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/screens/painter.h"

static void *create(void) { return calloc(1, 1); }
static void destroy(void *state) { free(state); }
static void update(void *state, const bs_screen_model *m, double now, bool entered) {}
static double animations_end(const void *state, double now) { return -1; }

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    const bs_model_playback *p = &m->playback;
    if (p->phase != BS_PLAYBACK_MESSAGE)
        return;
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

const bs_painter bs_painter_playback = {
    .name = "playback",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
