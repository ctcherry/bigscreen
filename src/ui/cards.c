/*
 * Card drawing shared by every screen that shows Titles as cards: the grids,
 * Home's rows and Search's results. Landscape cards (Home) join here.
 */
#include "ui/cards.h"

#include "ui/tween.h"

static void draw_placeholder(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r)
{
    /* A quiet placeholder: dark rounded card, title near the top as on the
     * reference posters, the year at the foot. */
    bs_gfx_rrect(r, BS_CARD_RADIUS, (bs_color){0.17f, 0.17f, 0.19f, 1}, (bs_color){0.095f, 0.095f, 0.11f, 1});
    float pad = 18;
    if (item->lines[0])
        bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, 27, r.x + pad, r.y + 62, r.w - 2 * pad, 35, 4,
                             BS_ALIGN_CENTER, item->lines[0], BS_COLOR_TEXT);
    if (item->lines[1])
        bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, 22, r.x + pad, r.y + r.h - 26, r.w - 2 * pad, 28, 1,
                             BS_ALIGN_CENTER, item->lines[1], BS_COLOR_TEXT_DIM);
}

void bs_card_draw_marks(const bs_model_item *item, bs_rect r)
{
    if (item->watched) {
        float d = 40, cx = r.x + r.w - 14 - d / 2, cy = r.y + 14 + d / 2;
        bs_gfx_rrect((bs_rect){cx - d / 2, cy - d / 2, d, d}, d / 2, (bs_color){0.05f, 0.05f, 0.06f, 0.78f},
                     (bs_color){0.05f, 0.05f, 0.06f, 0.78f});
        bs_gfx_line(cx - 9, cy + 1, cx - 3, cy + 7, 3.4f, BS_COLOR_TEXT);
        bs_gfx_line(cx - 3, cy + 7, cx + 9, cy - 6, 3.4f, BS_COLOR_TEXT);
    }
    if (item->progress > 0) {
        float inset = 14, h = 6, w = r.w - 2 * inset, y = r.y + r.h - inset - h;
        float f = item->progress > 1 ? 1 : (float)item->progress;
        bs_color track = {0.05f, 0.05f, 0.06f, 0.7f};
        bs_gfx_rrect((bs_rect){r.x + inset, y, w, h}, h / 2, track, track);
        float fw = w * f < h ? h : w * f;
        bs_gfx_rrect((bs_rect){r.x + inset, y, fw, h}, h / 2, BS_COLOR_AMBER, BS_COLOR_AMBER);
    }
}

double bs_card_draw_poster(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r)
{
    double fade_end = -1;
    const bs_texture *tex = bs_textures_get(ctx->textures, item->images[BS_IMAGE_POSTER], BS_ART_CARD);
    double t = tex ? (ctx->now_ms - tex->ready_ms) / BS_ART_FADE_MS : 0;
    float art = tex ? (float)bs_ease_out_cubic(t) : 0;
    if (art < 1)
        draw_placeholder(ctx, item, r);
    if (tex) {
        bs_gfx_image(r, BS_CARD_RADIUS, tex->id, art);
        double end = tex->ready_ms + BS_ART_FADE_MS;
        if (end > ctx->now_ms)
            fade_end = end;
    }
    bs_card_draw_marks(item, r);
    return fade_end;
}

