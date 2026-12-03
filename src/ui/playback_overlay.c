/* The Playback Overlay's drawing; see playback_overlay.h. */
#include "ui/hit.h"
#include "ui/playback_overlay.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "compat.h"
#include "core/timefmt.h"
#include "core/tunables.h"
#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/locale_os.h"
#include "ui/renderer.h"

/* Layout, in canvas units (1920x1080), inside the overscan-safe margins.
 * The title and bar start where the pages' content does (ticket 29), so
 * the title stays put from the Movie page into playback. */
/* The flat dim behind the overlay: about half the darkness of the old
 * flat bands (0.45 top, 0.6 bottom), so the picture stays clear. */
#define SCRIM_ALPHA 0.26f
#define EDGE_X BS_CONTENT_LEFT
#define BAR_W (BS_CONTENT_RIGHT - EDGE_X)
#define TITLE_BASELINE 128.0f
#define TITLE_SIZE 54.0f
#define BAR_Y 812.0f
#define BAR_H 8.0f
#define TIMES_BASELINE 872.0f
#define TIMES_SIZE 32.0f
#define BTN_Y 912.0f
#define BTN_H 76.0f
#define BTN_PAD 40.0f
#define BTN_MIN_W 180.0f
#define BTN_GAP 22.0f
#define BTN_RADIUS 16.0f
#define BTN_LABEL 32.0f
#define RING_GAP 5.0f
#define MAX_BUTTONS 6
#define MINI_Y 990.0f
#define MINI_H 6.0f
#define PREVIEW_SIZE 36.0f
#define DIM_FADE_MS 600.0

static const bs_color track_color = {1, 1, 1, 0.22f};
static const bs_color tick_color = {0, 0, 0, 0.75f};

void bs_overlay_paint_reset(bs_overlay_paint *o)
{
    *o = (bs_overlay_paint){.focus = -1, .snap = true};
    bs_tween_snap(&o->shown, 0);
    bs_tween_snap(&o->mini, 0);
    bs_tween_snap(&o->dim, 0);
}

void bs_overlay_paint_update(bs_overlay_paint *o, const bs_screen_model *m, double now)
{
    const bs_model_playback *p = &m->playback;
    bool running = p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED;
    double fade = o->seen ? BS_SCREEN_FADE_MS : 0;
    o->seen = true;
    /* In with a short fade; out at once, since its buttons leave the model. */
    if (running && p->overlay)
        bs_tween_retarget(&o->shown, 1, now, fade);
    else
        bs_tween_snap(&o->shown, 0);
    bs_tween_retarget(&o->mini, running && p->mini_bar ? 1 : 0, now, fade);
    bs_tween_retarget(&o->dim, running && p->dimmed ? 1 : 0, now, p->dimmed ? DIM_FADE_MS : BS_SCREEN_FADE_MS);
    int focus = p->overlay && m->focus.section >= 0 ? m->focus.item : -1;
    if (focus < 0 || o->focus < 0)
        o->snap = true;
    o->focus = focus;
}

double bs_overlay_paint_animations_end(const bs_overlay_paint *o, double now)
{
    double end = -1;
    const bs_tween *tw[] = {&o->shown, &o->mini, &o->dim, &o->ring_x, &o->ring_w};
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

/* ---- Pieces ----------------------------------------------------------------- */

static bs_color faded(bs_color c, float a) { return (bs_color){c.r, c.g, c.b, c.a * a}; }

static float fraction(int64_t ms, int64_t duration)
{
    if (duration <= 0 || ms <= 0)
        return 0;
    double f = (double)ms / (double)duration;
    return f > 1 ? 1 : (float)f;
}

/* "Ends at 10:42", in local time: 24-hour where the Household's clock
 * uses it (locale_os.h), else 12-hour without am/pm, as in the
 * reference. */
static void format_ends_at(int64_t wall_ms, char *buf, size_t size)
{
    time_t t = (time_t)(wall_ms / 1000);
    struct tm tm;
    if (!bs_localtime_r(&t, &tm)) {
        buf[0] = 0;
        return;
    }
    bool h24 = bs_ui_locale_24_hour();
    int hour = h24 ? tm.tm_hour : (tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12);
    snprintf(buf, size, "Ends at %d:%02d", hour, tm.tm_min);
}

/* The bar: the track, amber up to `ms`, chapter ticks, the playhead and,
 * while scrubbing, the preview marker with its time above it. */
static void draw_bar(const bs_model_playback *p, bs_paint_ctx *ctx, float y, float h, bool big_head, bool focused,
                     float label_y, float alpha)
{
    bs_rect track = {EDGE_X, y, BAR_W, h};
    bs_gfx_rrect(track, h / 2, faded(track_color, alpha), faded(track_color, alpha));
    float played = fraction(p->position_ms, p->duration_ms) * BAR_W;
    if (played > 0)
        bs_gfx_rrect((bs_rect){EDGE_X, y, played < h ? h : played, h}, h / 2, faded(bs_accent(), alpha),
                     faded(bs_accent(), alpha));
    for (size_t i = 0; i < p->chapter_count; i++) {
        float f = fraction(p->chapter_ms[i], p->duration_ms);
        if (f <= 0.002f || f >= 0.998f)
            continue;
        float x = EDGE_X + f * BAR_W;
        bs_gfx_rrect((bs_rect){x - 1.5f, y - 1, 3, h + 2}, 0, faded(tick_color, alpha), faded(tick_color, alpha));
    }
    float head_x = EDGE_X + played;
    float r = big_head ? (focused ? 13.0f : 9.0f) : 0;
    if (r > 0 && p->duration_ms > 0) {
        bs_rect head = {head_x - r, y + h / 2 - r, 2 * r, 2 * r};
        bs_gfx_rrect(head, r, faded(BS_COLOR_TEXT, alpha), faded(BS_COLOR_TEXT, alpha));
        if (focused)
            bs_gfx_ring(head, r, 3, 0, faded(bs_accent(), alpha));
    }
    if (p->scrubbing && p->preview_ms >= 0 && p->duration_ms > 0) {
        float px = EDGE_X + fraction(p->preview_ms, p->duration_ms) * BAR_W;
        float mh = h + 22;
        bs_rect marker = {px - 2.5f, y + h / 2 - mh / 2, 5, mh};
        bs_gfx_rrect(marker, 2.5f, faded(BS_COLOR_TEXT, alpha), faded(BS_COLOR_TEXT, alpha));
        char label[32];
        bs_format_position(p->preview_ms, label, sizeof label);
        float lw = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, PREVIEW_SIZE, label);
        float lx = px - lw / 2;
        if (lx < EDGE_X)
            lx = EDGE_X;
        if (lx + lw > EDGE_X + BAR_W)
            lx = EDGE_X + BAR_W - lw;
        bs_color plate = faded((bs_color){0, 0, 0, 0.6f}, alpha);
        bs_gfx_rrect((bs_rect){lx - 14, label_y - 8 - PREVIEW_SIZE, lw + 28, PREVIEW_SIZE + 18}, 10, plate, plate);
        bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, PREVIEW_SIZE, lx, label_y, label, faded(BS_COLOR_TEXT, alpha));
    }
}

static void draw_times(const bs_model_playback *p, bs_paint_ctx *ctx, float baseline, float size, bool with_ends,
                       float alpha)
{
    if (p->position_ms < 0)
        return;
    char elapsed[32], right[96], remaining[32], ends[48] = "";
    bs_format_position(p->position_ms, elapsed, sizeof elapsed);
    bs_text_draw(ctx->text, BS_FONT_MEDIUM, size, EDGE_X, baseline, elapsed, faded(BS_COLOR_TEXT, alpha));
    if (p->duration_ms <= 0)
        return;
    int64_t left = p->duration_ms - p->position_ms;
    bs_format_position(left > 0 ? left : 0, remaining, sizeof remaining);
    if (with_ends && p->ends_at_wall_ms >= 0)
        format_ends_at(p->ends_at_wall_ms, ends, sizeof ends);
    /* "−1:47:20" in full, then "Ends at" dimmer beside it. */
    snprintf(right, sizeof right, "\xE2\x88\x92%s", remaining);
    float ew = ends[0] ? bs_text_width(ctx->text, BS_FONT_REGULAR, size, ends) : 0;
    float gap = ends[0] ? 36 : 0;
    float rw = bs_text_width(ctx->text, BS_FONT_MEDIUM, size, right);
    float x = EDGE_X + BAR_W - ew - gap - rw;
    bs_text_draw(ctx->text, BS_FONT_MEDIUM, size, x, baseline, right, faded(BS_COLOR_TEXT, alpha));
    if (ends[0])
        bs_text_draw(ctx->text, BS_FONT_REGULAR, size, EDGE_X + BAR_W - ew, baseline, ends,
                     faded(BS_COLOR_TEXT_DIM, alpha));
}

static void draw_buttons(bs_overlay_paint *o, const bs_screen_model *m, bs_paint_ctx *ctx, float alpha)
{
    const bs_model_section *b = bs_model_find_section(m, BS_SECTION_BUTTONS);
    if (!b)
        return;
    float xs[MAX_BUTTONS], ws[MAX_BUTTONS];
    float x = EDGE_X;
    size_t count = b->item_count < MAX_BUTTONS ? b->item_count : MAX_BUTTONS;
    for (size_t i = 0; i < count; i++) {
        const bs_model_item *item = &b->items[i];
        const char *label = item->lines[0] ? item->lines[0] : "";
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, BTN_LABEL, label);
        float w = lw + 2 * BTN_PAD < BTN_MIN_W ? BTN_MIN_W : lw + 2 * BTN_PAD;
        xs[i] = x;
        ws[i] = w;
        bs_rect r = {x, BTN_Y, w, BTN_H};
        if (m->playback.overlay)
            bs_hit_item(m, b, (int)i, r);
        bs_color text = BS_COLOR_TEXT;
        if (item->primary) {
            bs_gfx_rrect(r, BTN_RADIUS, faded(bs_accent(), alpha), faded(bs_accent(), alpha));
            text = bs_accent_on();
        } else {
            bs_color fill = faded((bs_color){0.14f, 0.14f, 0.16f, 0.86f}, alpha);
            bs_gfx_rrect(r, BTN_RADIUS, fill, fill);
        }
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, BTN_LABEL, x + (w - lw) / 2, BTN_Y + BTN_H / 2 + 11, label,
                     faded(text, alpha));
        x += w + BTN_GAP;
    }
    int focus = o->focus;
    if (focus < 0 || (size_t)focus >= count)
        return;
    if (o->snap) {
        bs_tween_snap(&o->ring_x, xs[focus]);
        bs_tween_snap(&o->ring_w, ws[focus]);
        o->snap = false;
    } else {
        bs_tween_retarget(&o->ring_x, xs[focus], ctx->now_ms, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&o->ring_w, ws[focus], ctx->now_ms, BS_FOCUS_SLIDE_MS);
    }
    bs_rect ring = {(float)bs_tween_value(&o->ring_x, ctx->now_ms) - RING_GAP, BTN_Y - RING_GAP,
                    (float)bs_tween_value(&o->ring_w, ctx->now_ms) + 2 * RING_GAP, BTN_H + 2 * RING_GAP};
    bs_gfx_ring(ring, BTN_RADIUS + RING_GAP, 4, 0, faded(bs_accent(), alpha));
}

/* ---- Drawing ------------------------------------------------------------------- */

void bs_overlay_paint_draw(bs_overlay_paint *o, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    const bs_model_playback *p = &m->playback;
    double now = ctx->now_ms;
    float dim = (float)bs_tween_value(&o->dim, now);
    if (dim > 0) {
        bs_color black = {0, 0, 0, (float)(1.0 - BS_BURN_IN_DIM_OPACITY) * dim};
        bs_gfx_hgradient((bs_rect){0, 0, BS_CANVAS_W, BS_CANVAS_H}, black, black);
    }

    float mini = (float)bs_tween_value(&o->mini, now);
    float a = (float)bs_tween_value(&o->shown, now);
    /* One flat dim over the whole picture while the overlay or the mini bar
     * is up, fading with them, so text reads over any picture. Flat, as
     * everything in the Player: a fade bands in 8-bit PQ (an HDR film at
     * 4K60 over an 18 Gbps link), and dithering was declined at the TV,
     * as were flat bands top and bottom. */
    float veil = a > mini ? a : mini;
    if (veil > 0) {
        bs_color c = {0, 0, 0, SCRIM_ALPHA * veil};
        bs_gfx_rrect((bs_rect){0, 0, BS_CANVAS_W, BS_CANVAS_H}, 0, c, c);
    }
    if (mini > 0) {
        /* The bar, the time, and the preview. */
        draw_bar(p, ctx, MINI_Y, MINI_H, false, false, MINI_Y - 74, mini);
        draw_times(p, ctx, MINI_Y - 22, 28, false, mini);
    }

    if (a <= 0)
        return;
    if (p->title)
        bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, TITLE_SIZE, EDGE_X, TITLE_BASELINE, BAR_W, 64, 1,
                             BS_ALIGN_LEFT, p->title, faded(BS_COLOR_TEXT, a));
    draw_bar(p, ctx, BAR_Y, BAR_H, true, p->bar_focused, BAR_Y - 26, a);
    draw_times(p, ctx, TIMES_BASELINE, TIMES_SIZE, true, a);
    draw_buttons(o, m, ctx, a);
}
