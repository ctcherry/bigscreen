/* The Info Panel's drawing; see info_panel.h. */
#include "ui/info_panel.h"

#include "ui/gfx.h"
#include "ui/grid_layout.h"

/* In canvas units (1920x1080): right-aligned with the overlay's bar, below
 * its title (baseline 128). */
#define PANEL_W 860.0f
#define PANEL_X (BS_CONTENT_RIGHT - PANEL_W)
#define PANEL_Y 172.0f
#define PANEL_PAD 28.0f
#define PANEL_RADIUS 18.0f
#define ROW_H 40.0f
#define TEXT_SIZE 26.0f
#define LABEL_W 150.0f
#define BASELINE_DROP 28.0f /* from a row's top to its baseline */

void bs_info_panel_draw(const bs_model_playback *pb, bs_paint_ctx *ctx)
{
    if (!pb->info_panel)
        return;
    size_t rows = pb->info_row_count ? pb->info_row_count : 1;
    float h = 2 * PANEL_PAD + (float)rows * ROW_H;
    bs_color bg = {0.03f, 0.03f, 0.04f, 0.82f};
    bs_gfx_rrect((bs_rect){PANEL_X, PANEL_Y, PANEL_W, h}, PANEL_RADIUS, bg, bg);
    float x = PANEL_X + PANEL_PAD, y = PANEL_Y + PANEL_PAD + BASELINE_DROP;
    if (!pb->info_row_count) {
        bs_text_draw(ctx->text, BS_FONT_REGULAR, TEXT_SIZE, x, y, "Reading\xe2\x80\xa6", BS_COLOR_TEXT_DIM);
        return;
    }
    float value_x = x + LABEL_W, value_w = PANEL_X + PANEL_W - PANEL_PAD - value_x;
    for (size_t i = 0; i < pb->info_row_count; i++, y += ROW_H) {
        const bs_model_stat_row *r = &pb->info_rows[i];
        bs_text_draw(ctx->text, BS_FONT_REGULAR, TEXT_SIZE, x, y, r->label ? r->label : "", BS_COLOR_TEXT_DIM);
        bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, TEXT_SIZE, value_x, y, value_w, ROW_H, 1, BS_ALIGN_LEFT,
                             r->value ? r->value : "", BS_COLOR_TEXT);
    }
}
