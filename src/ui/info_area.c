#include "ui/info_area.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ui/gfx.h"
#include "ui/info_extent.h"
#include "ui/title_fit.h"
#include "ui/tween.h"

/* At scale 1 (bs_info_layout.scale). */
#define TITLE_SIZE (96.0f * S)
#define TITLE_LINE (100.0f * S)
#define DETAILS_SIZE (34.0f * S)
#define DETAILS_GAP (BS_INFO_DETAILS_GAP * S) /* logo bottom to the details baseline */
#define OVERVIEW_SIZE (BS_INFO_OVERVIEW_SIZE * S)
#define OVERVIEW_LINE (BS_INFO_OVERVIEW_LINE * S)
#define OVERVIEW_GAP (BS_INFO_OVERVIEW_GAP * S) /* details baseline to the first overview baseline */
#define TAG_SIZE (28.0f * S)
#define TAG_PAD (18.0f * S)

static float scale_of(const bs_info_layout *L) { return L->scale > 0 ? L->scale : 1.0f; }

static void append(char *buf, size_t size, const char *part)
{
    size_t len = strlen(buf);
    if (len)
        snprintf(buf + len, size - len, " · %s", part);
    else
        snprintf(buf, size, "%s", part);
}

void bs_info_details_line(const bs_model_info *info, char *buf, size_t size)
{
    char part[64];
    buf[0] = 0;
    if (info->year > 0) {
        snprintf(part, sizeof part, "%d", info->year);
        append(buf, size, part);
    }
    if (info->runtime_min > 0) {
        int h = info->runtime_min / 60, m = info->runtime_min % 60;
        if (h && m)
            snprintf(part, sizeof part, "%dh %dm", h, m);
        else if (h)
            snprintf(part, sizeof part, "%dh", h);
        else
            snprintf(part, sizeof part, "%dm", m);
        append(buf, size, part);
    }
    if (info->season_count > 0) {
        snprintf(part, sizeof part, "%d Season%s", info->season_count, info->season_count == 1 ? "" : "s");
        append(buf, size, part);
    }
    if (info->certification && info->certification[0])
        append(buf, size, info->certification);
    if (info->rating > 0) {
        snprintf(part, sizeof part, "★ %.1f", info->rating);
        append(buf, size, part);
    }
}

float bs_media_badges_draw(const bs_model_info *info, bs_paint_ctx *ctx, float x, float baseline, float size)
{
    float pad = size * 0.62f, h = size * 1.55f, gap = size * 0.42f;
    bs_color fill = {0.94f, 0.92f, 0.88f, 0.16f};
    for (int i = 0; i < BS_MODEL_MEDIA_BADGES && info->media_badges[i]; i++) {
        const char *b = info->media_badges[i];
        float w = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, size, b) + 2 * pad;
        /* Centred on the type's x-height band, as the Follow tag. */
        bs_rect pill = {x, baseline - size * 0.36f - h / 2, w, h};
        bs_gfx_rrect(pill, size * 0.36f, fill, fill);
        bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, size, x + pad, baseline, b, BS_COLOR_TEXT);
        x += w + gap;
    }
    return x;
}

/* The title as styled text, sitting on `bottom`: one line, or two when it
 * doesn't fit, its top never above the safe margin (ticket 31). A long
 * title takes whichever is larger: one line shrunk to a fixed step that
 * fits the width, or two lines at the size that fits under the margin
 * (title_fit.h). */
#define TITLE_ASCENT 0.8f /* of the size: the tallest glyphs above the baseline */
static void draw_title(const char *title, const bs_info_layout *L, bs_paint_ctx *ctx, float alpha)
{
    float S = scale_of(L);
    if (!title || alpha <= 0)
        return;
    bs_color c = BS_COLOR_TEXT;
    c.a *= alpha;
    float w = L->logo_max_w + 240; /* text may run a little wider than a logo */
    float bottom = L->logo_bottom - 24 * S, room = bottom - BS_SAFE_Y;
    float size = TITLE_SIZE, line = TITLE_LINE / TITLE_SIZE; /* line height per unit size */
    if (size * TITLE_ASCENT > room)
        size = room / TITLE_ASCENT;
    float tw = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, size, title);
    /* One line at a fixed step, not a size per Title (US-6: each size is a
     * font face). */
    bs_title_fit fit = bs_title_fit_for(w, size, room / (line + TITLE_ASCENT), tw);
    size = fit.size;
    int lines = fit.lines;
    float baseline = bottom - (lines == 2 ? size * line : 0);
    bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, size, L->x, baseline, w, size * line, lines, BS_ALIGN_LEFT,
                         title, c);
}

float bs_info_area_draw(const bs_model_info *info, const bs_info_layout *L, bs_paint_ctx *ctx, double *fade_end)
{
    float S = scale_of(L);
    if (!info->present)
        return L->logo_bottom;
    const char *logo_handle = info->images[BS_IMAGE_CLEARLOGO];
    const bs_texture *logo = logo_handle ? bs_textures_get(ctx->textures, logo_handle, BS_ART_LOGO) : NULL;
    float logo_alpha = 0;
    if (logo && logo->w > 0 && logo->h > 0) {
        double end = logo->ready_ms + BS_ART_FADE_MS;
        logo_alpha = (float)bs_ease_out_cubic((ctx->now_ms - logo->ready_ms) / BS_ART_FADE_MS);
        if (end > ctx->now_ms && end > *fade_end)
            *fade_end = end;
        /* Fit the box, keeping the aspect; sit on the bottom line, left. */
        float scale = L->logo_max_w / (float)logo->w;
        if ((float)logo->h * scale > L->logo_max_h)
            scale = L->logo_max_h / (float)logo->h;
        float w = (float)logo->w * scale, h = (float)logo->h * scale;
        bs_gfx_image((bs_rect){L->x, L->logo_bottom - h, w, h}, 0, logo->id, logo_alpha);
    }
    draw_title(info->title, L, ctx, 1 - logo_alpha);

    float y = L->logo_bottom + DETAILS_GAP;
    char details[256];
    bs_info_details_line(info, details, sizeof details);
    float tag_x = L->x;
    if (details[0]) {
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, DETAILS_SIZE, L->x, y, details, BS_COLOR_TEXT);
        tag_x += bs_text_width(ctx->text, BS_FONT_MEDIUM, DETAILS_SIZE, details) + 28 * S;
    }
    /* The Follow State tag: a quiet outlined pill after the details. */
    if (info->tag && info->tag[0]) {
        float tw = bs_text_width(ctx->text, BS_FONT_MEDIUM, TAG_SIZE, info->tag);
        bs_rect pill = {tag_x, y - DETAILS_SIZE + 2 * S, tw + 2 * TAG_PAD, DETAILS_SIZE + 12 * S};
        bs_color edge = {0.94f, 0.92f, 0.88f, 0.55f};
        bs_gfx_ring(pill, pill.h / 2, 2, 0, edge);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, TAG_SIZE, tag_x + TAG_PAD, y - 1 * S, info->tag, BS_COLOR_TEXT);
    }
    if (L->media) {
        float bx = details[0] || (info->tag && info->tag[0]) ? tag_x : L->x;
        if (info->tag && info->tag[0])
            bx += bs_text_width(ctx->text, BS_FONT_MEDIUM, TAG_SIZE, info->tag) + 2 * TAG_PAD + 28 * S;
        bs_media_badges_draw(info, ctx, bx, y, 28 * S);
        if (info->media && info->media[0]) {
            y += BS_INFO_MEDIA_LINE * S;
            bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, 28 * S, L->x, y, L->width + 400 * S, 0, 1, BS_ALIGN_LEFT,
                                 info->media, BS_COLOR_TEXT_DIM);
        }
    }
    if (!details[0] && !(info->tag && info->tag[0]) && !(L->media && info->media_badges[0]))
        y -= DETAILS_GAP / 2;
    if (info->overview && info->overview[0] && L->overview_lines > 0) {
        y += OVERVIEW_GAP;
        int n = bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, OVERVIEW_SIZE, L->x, y, L->width, OVERVIEW_LINE,
                                     L->overview_lines, BS_ALIGN_LEFT, info->overview, BS_COLOR_TEXT);
        y += OVERVIEW_LINE * (float)(n > 0 ? n - 1 : 0);
    }
    return y;
}
