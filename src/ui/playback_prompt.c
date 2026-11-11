/* Auto-play's drawing; see playback_prompt.h. */
#include "ui/playback_prompt.h"

#include <stdio.h>
#include <string.h>

#include "core/tunables.h"
#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/hit.h"
#include "ui/grid_layout.h"
#include "ui/renderer.h"

/* The prompt card, in canvas units (1920x1080), bottom right inside the
 * overscan-safe margins; lifted above the overlay's bar when it shows. */
#define CARD_W 620.0f
#define CARD_H 218.0f
#define CARD_X (BS_CONTENT_RIGHT - CARD_W) /* ends where the overlay's bar does */
#define CARD_Y 782.0f
#define CARD_Y_LIFTED 520.0f
#define CARD_PAD 32.0f
#define CARD_RADIUS 18.0f

/* The end screens. */
#define END_DIM 0.45f
#define END_TITLE_BASELINE 500.0f
#define END_TITLE_SIZE 72.0f
#define END_BTN_Y 580.0f
#define END_BTN_H 84.0f
#define END_BTN_PAD 48.0f
#define END_BTN_RADIUS 18.0f
#define END_LABEL 36.0f

static const bs_rect full = {0, 0, BS_CANVAS_W, BS_CANVAS_H};

static bs_color faded(bs_color c, float a) { return (bs_color){c.r, c.g, c.b, c.a * a}; }

void bs_prompt_paint_init(bs_prompt_paint *o)
{
    memset(o, 0, sizeof *o);
    bs_tween_snap(&o->shown, 0);
    bs_tween_snap(&o->lift, 0);
}

void bs_prompt_paint_clear(bs_prompt_paint *o)
{
    bs_backdrop_clear(&o->backdrop);
    bs_prompt_paint_init(o);
}

void bs_prompt_paint_update(bs_prompt_paint *o, const bs_screen_model *m, double now)
{
    const bs_model_playback *p = &m->playback;
    double fade = o->seen ? BS_SCREEN_FADE_MS : 0;
    o->seen = true;
    bool running = p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED;
    bs_tween_retarget(&o->shown, running && p->prompt ? 1 : 0, now, fade);
    bs_tween_retarget(&o->lift, p->overlay ? 1 : 0, now, fade);
    bool end = p->phase == BS_PLAYBACK_END;
    if (end && !o->end)
        bs_backdrop_reset(&o->backdrop); /* fades in from black */
    if (end && m->info.present)
        bs_backdrop_set_images(&o->backdrop, m->info.images);
    o->end = end;
}

double bs_prompt_paint_animations_end(const bs_prompt_paint *o, double now)
{
    double end = -1;
    const bs_tween *tw[] = {&o->shown, &o->lift};
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    if (o->end) {
        double b = bs_backdrop_animations_end(&o->backdrop, now);
        if (b > end)
            end = b;
    }
    return end;
}

/* ---- The prompt ----------------------------------------------------------------- */

static void draw_prompt(bs_prompt_paint *o, const bs_model_playback *p, bs_paint_ctx *ctx)
{
    float a = (float)bs_tween_value(&o->shown, ctx->now_ms);
    if (a <= 0 || !p->prompt_label)
        return;
    float lift = (float)bs_tween_value(&o->lift, ctx->now_ms);
    float y = CARD_Y + (CARD_Y_LIFTED - CARD_Y) * lift;
    bs_rect card = {CARD_X, y, CARD_W, CARD_H};
    bs_gfx_soft_rect(card, CARD_RADIUS, 24, faded((bs_color){0, 0, 0, 0.5f}, a));
    bs_gfx_rrect(card, CARD_RADIUS, faded((bs_color){0.11f, 0.11f, 0.12f, 0.94f}, a),
                 faded((bs_color){0.07f, 0.07f, 0.08f, 0.94f}, a));

    /* "Next episode · S2·E6 · Title": the kicker, then the Episode. */
    const char *label = p->prompt_label;
    const char *sep = strstr(label, " · ");
    char kicker[64];
    snprintf(kicker, sizeof kicker, "%.*s", sep ? (int)(sep - label) : (int)strlen(label), label);
    const char *episode = sep ? sep + strlen(" · ") : "";
    float x = CARD_X + CARD_PAD, w = CARD_W - 2 * CARD_PAD;
    bs_text_draw(ctx->text, BS_FONT_MEDIUM, 26, x, y + CARD_PAD + 22, kicker, faded(bs_accent(), a));
    bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, 38, x, y + CARD_PAD + 72, w, 46, 1, BS_ALIGN_LEFT, episode,
                         faded(BS_COLOR_TEXT, a));

    /* The countdown: seconds left, and a bar running down with them. */
    char left[48];
    if (p->phase == BS_PLAYBACK_PAUSED)
        snprintf(left, sizeof left, "Paused · %d s", p->countdown_s);
    else
        snprintf(left, sizeof left, "Plays in %d s", p->countdown_s);
    float base = y + CARD_H - CARD_PAD - 4;
    bs_text_draw(ctx->text, BS_FONT_MEDIUM, 28, x, base, left, faded(BS_COLOR_TEXT, a));
    const char *hint = "OK play now  ·  Back dismiss";
    float hw = bs_text_width(ctx->text, BS_FONT_REGULAR, 24, hint);
    bs_text_draw(ctx->text, BS_FONT_REGULAR, 24, x + w - hw, base, hint, faded(BS_COLOR_TEXT_DIM, a));
    int total = p->countdown_total_s > 0 ? p->countdown_total_s : BS_AUTOPLAY_COUNTDOWN_MS / 1000;
    float f = (float)p->countdown_s / (float)total;
    if (f > 1)
        f = 1;
    bs_rect track = {x, y + 130, w, 5};
    bs_gfx_rrect(track, 2.5f, faded((bs_color){1, 1, 1, 0.18f}, a), faded((bs_color){1, 1, 1, 0.18f}, a));
    if (f > 0)
        bs_gfx_rrect((bs_rect){x, y + 130, w * f, 5}, 2.5f, faded(bs_accent(), a), faded(bs_accent_low(), a));
}

/* ---- The end screens ----------------------------------------------------------- */

static void draw_end(bs_prompt_paint *o, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    const bs_model_playback *p = &m->playback;
    bs_gfx_hgradient(full, BS_COLOR_BG, BS_COLOR_BG);
    bs_backdrop_draw(&o->backdrop, ctx->textures, ctx->now_ms);
    bs_color dim = {0, 0, 0, END_DIM};
    bs_gfx_hgradient(full, dim, dim);

    const char *title = p->end_title ? p->end_title : "";
    float tw = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, END_TITLE_SIZE, title);
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, END_TITLE_SIZE, (BS_CANVAS_W - tw) / 2, END_TITLE_BASELINE, title,
                 BS_COLOR_TEXT);

    const bs_model_section *b = bs_model_find_section(m, BS_SECTION_BUTTONS);
    if (!b || !b->item_count) {
        const char *hint = "Press Back to return";
        float hw = bs_text_width(ctx->text, BS_FONT_REGULAR, 34, hint);
        bs_text_draw(ctx->text, BS_FONT_REGULAR, 34, (BS_CANVAS_W - hw) / 2, END_BTN_Y + 50, hint,
                     BS_COLOR_TEXT_DIM);
        return;
    }
    const char *label = b->items[0].lines[0] ? b->items[0].lines[0] : "";
    float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, END_LABEL, label);
    float w = lw + 2 * END_BTN_PAD;
    bs_rect r = {(BS_CANVAS_W - w) / 2, END_BTN_Y, w, END_BTN_H};
    bs_hit_item(m, b, 0, r);
    bs_gfx_rrect(r, END_BTN_RADIUS, bs_accent(), bs_accent_low());
    bs_text_draw(ctx->text, BS_FONT_MEDIUM, END_LABEL, r.x + END_BTN_PAD, END_BTN_Y + END_BTN_H / 2 + 12, label,
                 bs_accent_on());
    if (m->focus.section >= 0) {
        bs_rect ring = {r.x - 6, r.y - 6, r.w + 12, r.h + 12};
        bs_gfx_ring(ring, END_BTN_RADIUS + 6, 4, 12, bs_accent());
    }
}

void bs_prompt_paint_draw(bs_prompt_paint *o, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    if (m->playback.phase == BS_PLAYBACK_END) {
        draw_end(o, m, ctx);
        return;
    }
    draw_prompt(o, &m->playback, ctx);
}
