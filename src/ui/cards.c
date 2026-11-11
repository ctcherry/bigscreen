/*
 * Card drawing shared by every screen that shows Titles as cards: the grids,
 * Home's rows and Search's results.
 */
#include "ui/cards.h"

#include "ui/accent.h"
#include "ui/text.h"
#include "ui/tween.h"

#include <stddef.h>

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

void bs_cant_play_glyph(float cx, float cy, float d, bs_color c)
{
    float w = d * 0.12f;
    bs_gfx_ring((bs_rect){cx - d / 2, cy - d / 2, d, d}, d / 2, w, 0, c);
    float k = d * 0.5f * 0.70710678f - w / 2;
    bs_gfx_line(cx - k, cy - k, cx + k, cy + k, w, c);
}

void bs_cant_play_line(bs_paint_ctx *ctx, const char *reason, float x, float baseline, float size, float max_w)
{
    if (!reason || !*reason)
        return;
    float d = size * 0.9f;
    bs_cant_play_glyph(x + d / 2, baseline - size * 0.36f, d, BS_COLOR_CANT_PLAY);
    float tx = x + d + size * 0.45f;
    const char *lead = "Can't play \xc2\xb7 ";
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, size, tx, baseline, lead, BS_COLOR_CANT_PLAY);
    tx += bs_text_width(ctx->text, BS_FONT_SEMIBOLD, size, lead);
    bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, size, tx, baseline, max_w - (tx - x), size * 1.2f, 1,
                         BS_ALIGN_LEFT, reason, BS_COLOR_TEXT_DIM);
}

void bs_card_draw_marks(const bs_model_item *item, bs_rect r)
{
    if (item->unplayable) {
        /* Top left, on a dark disc, so it reads over any art. */
        float d = 40, cx = r.x + 14 + d / 2, cy = r.y + 14 + d / 2;
        bs_color disc = {0.05f, 0.05f, 0.06f, 0.82f};
        bs_gfx_rrect((bs_rect){cx - d / 2, cy - d / 2, d, d}, d / 2, disc, disc);
        bs_cant_play_glyph(cx, cy, d * 0.62f, BS_COLOR_CANT_PLAY);
    }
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
        bs_gfx_rrect((bs_rect){r.x + inset, y, fw, h}, h / 2, bs_accent(), bs_accent());
    }
}

double bs_card_draw_poster(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r)
{
    double fade_end = -1;
    const bs_texture *tex = bs_textures_get_card(ctx->textures, item->images[BS_IMAGE_POSTER], BS_ART_CARD);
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


/* ---- Landscape cards ---------------------------------------------------------- */

static float fade_in(const bs_paint_ctx *ctx, const bs_texture *tex, double *fade_end)
{
    if (!tex)
        return 0;
    double end = tex->ready_ms + BS_ART_FADE_MS;
    if (end > ctx->now_ms && end > *fade_end)
        *fade_end = end;
    return (float)bs_ease_out_cubic((ctx->now_ms - tex->ready_ms) / BS_ART_FADE_MS);
}

double bs_card_draw_landscape(bs_paint_ctx *ctx, const bs_model_item *item, bs_rect r)
{
    double fade_end = -1;
    const char *fanart = item->images[BS_IMAGE_FANART];
    const bs_texture *art = fanart ? bs_textures_get_card(ctx->textures, fanart, BS_ART_LANDSCAPE)
                                   : item->images[BS_IMAGE_POSTER]
                                         ? bs_textures_get_card(ctx->textures, item->images[BS_IMAGE_POSTER], BS_ART_BACKDROP)
                                         : NULL;
    float art_alpha = fade_in(ctx, art, &fade_end);
    if (art_alpha < 1)
        bs_gfx_rrect(r, BS_CARD_RADIUS, (bs_color){0.17f, 0.17f, 0.19f, 1}, (bs_color){0.095f, 0.095f, 0.11f, 1});
    if (art)
        bs_gfx_image(r, BS_CARD_RADIUS, art->id, art_alpha);
    /* Shade toward the foot so the line reads over bright art. The fanart
     * card has it baked in (artwork.h), so it is drawn only over what the
     * art doesn't cover yet. */
    float foot = fanart ? 1 - art_alpha : 1;
    if (foot > 0)
        bs_gfx_rrect(r, BS_CARD_RADIUS, (bs_color){0, 0, 0, 0}, (bs_color){0, 0, 0, BS_ART_LANDSCAPE_FOOT * foot});
    /* A Missing card is dimmed: there is nothing to play yet. */
    bool missing = item->card == BS_CARD_MISSING;
    if (missing)
        bs_gfx_rrect(r, BS_CARD_RADIUS, (bs_color){0.05f, 0.05f, 0.06f, 0.55f}, (bs_color){0.05f, 0.05f, 0.06f, 0.55f});

    /* The clearlogo toward the upper left, or the title as styled text. */
    float pad = r.w * 0.05f;
    bs_rect box = {r.x + pad, r.y + pad, r.w * 0.58f, r.h * 0.36f};
    const char *logo_handle = item->images[BS_IMAGE_CLEARLOGO];
    const bs_texture *logo = logo_handle ? bs_textures_get(ctx->textures, logo_handle, BS_ART_LOGO) : NULL;
    float logo_alpha = logo && logo->w > 0 && logo->h > 0 ? fade_in(ctx, logo, &fade_end) : 0;
    if (logo_alpha > 0) {
        float scale = box.w / (float)logo->w;
        if ((float)logo->h * scale > box.h)
            scale = box.h / (float)logo->h;
        bs_gfx_image((bs_rect){box.x, box.y, (float)logo->w * scale, (float)logo->h * scale}, 0, logo->id, logo_alpha);
    }
    if (logo_alpha < 1 && item->lines[0]) {
        bs_color c = BS_COLOR_TEXT;
        c.a *= 1 - logo_alpha;
        float size = r.h * 0.15f;
        bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, size, box.x, box.y + size, box.w + pad, size * 1.08f, 2,
                             BS_ALIGN_LEFT, item->lines[0], c);
    }

    /* "S2·E5 · Title" along the foot, above the Resume Point bar. */
    if (item->lines[1]) {
        float size = r.h * 0.095f;
        float baseline = r.y + r.h - (item->progress > 0 ? 34.0f : 22.0f);
        bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, size, r.x + pad * 0.9f, baseline, r.w - 1.8f * pad, size, 1,
                             BS_ALIGN_LEFT, item->lines[1], missing ? BS_COLOR_TEXT_DIM : BS_COLOR_TEXT);
    }

    if (item->badge) {
        float size = r.h * 0.085f, bpad = size * 0.6f;
        float bw = bs_text_width(ctx->text, BS_FONT_MEDIUM, size, item->badge) + 2 * bpad, bh = size * 1.7f;
        bs_rect pill = {r.x + r.w - 14 - bw, r.y + 14, bw, bh};
        bs_color bg = {0.05f, 0.05f, 0.06f, 0.78f};
        bs_gfx_rrect(pill, bh / 2, bg, bg);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, size, pill.x + bpad, pill.y + bh / 2 + size * 0.36f, item->badge,
                     BS_COLOR_TEXT);
    }
    bs_card_draw_marks(item, r);
    return fade_end;
}
