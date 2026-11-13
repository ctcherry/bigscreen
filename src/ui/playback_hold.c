/* The hold screen; see playback_hold.h. */
#include "ui/playback_hold.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "ui/art_boxes.h"
#include "ui/gfx.h"
#include "ui/tween.h"

#define DIM 0.35f            /* black over the (already darkened) backdrop */
#define LOGO_MAX_W BS_ART_BOX_HOLD_LOGO_W
#define LOGO_MAX_H BS_ART_BOX_HOLD_LOGO_H
#define LOGO_CENTER_Y 470.0f
#define SPINNER_Y 860.0f
#define SPINNER_R 16.0f
#define SPINNER_SEGMENTS 10
#define SPINNER_PERIOD_MS 1100.0

static const bs_rect full = {0, 0, BS_CANVAS_W, BS_CANVAS_H};

static bool holding(bs_playback_phase phase) { return phase == BS_PLAYBACK_STARTING || phase == BS_PLAYBACK_HOLD; }

void bs_playback_hold_init(bs_playback_hold *h)
{
    memset(h, 0, sizeof *h);
    h->fade_t0 = -1;
}

void bs_playback_hold_clear(bs_playback_hold *h)
{
    bs_backdrop_clear(&h->backdrop);
    free(h->logo);
    bs_playback_hold_init(h);
}

static void set_logo(bs_playback_hold *h, const char *handle)
{
    if ((h->logo && handle && strcmp(h->logo, handle) == 0) || (!h->logo && !handle))
        return;
    free(h->logo);
    h->logo = handle ? bs_xstrdup(handle) : NULL;
}

void bs_playback_hold_update(bs_playback_hold *h, const bs_screen_model *m, double now_ms, bool entered)
{
    bs_playback_phase phase = m->playback.phase;
    if (holding(phase)) {
        if (!h->shown || entered) {
            bs_backdrop_reset(&h->backdrop); /* fades in from black */
            h->spin_t0 = now_ms;
        }
        h->shown = true;
        h->fade_t0 = -1;
        if (m->info.present) {
            bs_backdrop_set_images(&h->backdrop, m->info.images);
            set_logo(h, m->info.images[BS_IMAGE_CLEARLOGO]);
        }
    } else if (h->shown && (phase == BS_PLAYBACK_PLAYING || phase == BS_PLAYBACK_PAUSED)) {
        if (h->fade_t0 < 0)
            h->fade_t0 = now_ms; /* audio and video start: fade through black */
    } else {
        h->shown = false;
        h->fade_t0 = -1;
    }
}

double bs_playback_hold_animations_end(const bs_playback_hold *h, double now_ms)
{
    if (!h->shown)
        return -1;
    if (h->fade_t0 >= 0) {
        double end = h->fade_t0 + BS_HOLD_FADE_OUT_MS + BS_HOLD_FADE_IN_MS;
        return end > now_ms ? end : -1;
    }
    /* The spinner turns for as long as the hold lasts (a few seconds). */
    double end = bs_backdrop_animations_end(&h->backdrop, now_ms);
    return end > now_ms + 1 ? end : now_ms + 1;
}

static void draw_logo(bs_playback_hold *h, bs_paint_ctx *ctx)
{
    const bs_texture *logo = h->logo ? bs_textures_get(ctx->textures, h->logo, BS_ART_LOGO) : NULL;
    if (!logo || logo->w <= 0 || logo->h <= 0)
        return;
    float scale = LOGO_MAX_W / (float)logo->w;
    if ((float)logo->h * scale > LOGO_MAX_H)
        scale = LOGO_MAX_H / (float)logo->h;
    float w = (float)logo->w * scale, hh = (float)logo->h * scale;
    float alpha = (float)bs_ease_out_cubic((ctx->now_ms - logo->ready_ms) / BS_ART_FADE_MS);
    bs_gfx_image((bs_rect){(BS_CANVAS_W - w) / 2, LOGO_CENTER_Y - hh / 2, w, hh}, 0, logo->id, alpha);
}

/* A ring of short strokes with a soft tail turning round it. */
void bs_spinner_draw(float cx, float cy, float radius, double t0_ms, double now_ms)
{
    double turn = fmod((now_ms - t0_ms) / SPINNER_PERIOD_MS, 1.0);
    for (int i = 0; i < SPINNER_SEGMENTS; i++) {
        double a = 2.0 * M_PI * i / SPINNER_SEGMENTS - M_PI / 2;
        /* How far behind the head this stroke is, 0..1. */
        double behind = fmod(turn - (double)i / SPINNER_SEGMENTS + 1.0, 1.0);
        bs_color c = BS_COLOR_TEXT;
        c.a = 0.10f + 0.45f * (float)pow(1.0 - behind, 3.0);
        float x0 = cx + (float)cos(a) * radius * 0.55f, y0 = cy + (float)sin(a) * radius * 0.55f;
        float x1 = cx + (float)cos(a) * radius, y1 = cy + (float)sin(a) * radius;
        bs_gfx_line(x0, y0, x1, y1, radius * 0.19f, c);
    }
}

static void draw_spinner(bs_playback_hold *h, double now_ms)
{
    bs_spinner_draw(BS_CANVAS_W / 2.0f, SPINNER_Y, SPINNER_R, h->spin_t0, now_ms);
}

static void draw_hold(bs_playback_hold *h, bs_paint_ctx *ctx, bool spinner)
{
    bs_gfx_hgradient(full, BS_COLOR_BG, BS_COLOR_BG); /* over mpv's paused frame */
    bs_backdrop_draw(&h->backdrop, ctx->textures, ctx->now_ms);
    bs_color dim = {0, 0, 0, DIM};
    bs_gfx_hgradient(full, dim, dim);
    draw_logo(h, ctx);
    if (spinner)
        draw_spinner(h, ctx->now_ms);
}

void bs_playback_hold_draw(bs_playback_hold *h, bs_paint_ctx *ctx)
{
    if (!h->shown)
        return;
    float base = bs_gfx_alpha();
    if (h->fade_t0 < 0) {
        draw_hold(h, ctx, true);
        return;
    }
    double t = ctx->now_ms - h->fade_t0;
    bs_color black = {0, 0, 0, 1};
    if (t < BS_HOLD_FADE_OUT_MS) {
        /* The hold screen fades to black... */
        bs_gfx_hgradient(full, black, black);
        bs_gfx_set_alpha(base * (float)(1.0 - bs_ease_out_cubic(t / BS_HOLD_FADE_OUT_MS)));
        draw_hold(h, ctx, false);
        bs_gfx_set_alpha(base);
    } else if (t < BS_HOLD_FADE_OUT_MS + BS_HOLD_FADE_IN_MS) {
        /* ...and the black into the video. */
        black.a = (float)(1.0 - bs_ease_out_cubic((t - BS_HOLD_FADE_OUT_MS) / BS_HOLD_FADE_IN_MS));
        bs_gfx_hgradient(full, black, black);
    } else {
        h->shown = false;
        h->fade_t0 = -1;
    }
}
