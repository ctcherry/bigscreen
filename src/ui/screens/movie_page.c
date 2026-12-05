/*
 * The Movie page (visual reference A-movie-detail): the backdrop full
 * screen (backdrop.h: fanart, else the blurred poster; cross-fading), the
 * information area over it (info_area.h: clearlogo or styled title,
 * details line with the Media Facts badges after it, the Media Facts
 * details line, overview), and one row of rounded buttons. The primary
 * button is filled amber even when not focused; the others are dark and
 * neutral; the focus ring slides between them. A disabled button (the
 * "No longer in the Library" state) has dimmed text and no ring.
 */
#include <stdlib.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/art_boxes.h"
#include "ui/hit.h"
#include "ui/backdrop.h"
#include "ui/cards.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/info_area.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define LEFT BS_CONTENT_LEFT /* content edge, beside the rail (ticket 29) */
#define LOGO_BOTTOM 330.0f
#define LOGO_MAX_W BS_ART_BOX_MOVIE_LOGO_W
#define LOGO_MAX_H BS_ART_BOX_MOVIE_LOGO_H
#define TEXT_W 1000.0f
#define OVERVIEW_LINES 5
#define BTN_GAP_ABOVE 84.0f /* the last overview baseline to the buttons' top */
#define BTN_Y_MIN 560.0f
#define BTN_Y_MAX 830.0f /* room for the Media Facts line above a full overview */
#define BTN_H 92.0f
#define BTN_PAD 46.0f
#define BTN_MIN_W 200.0f
#define BTN_GAP 26.0f
#define BTN_RADIUS 18.0f
#define BTN_LABEL 36.0f
#define RING_GAP 5.0f
#define MAX_BUTTONS 8

typedef struct page_paint {
    bs_backdrop backdrop;
    int focus;   /* -1 = none */
    bool snap;   /* the next draw snaps the ring instead of sliding */
    bs_tween ring_x, ring_w;
    double fade_end; /* a logo fade still running; -1 = none */
} page_paint;

static void *create(void)
{
    page_paint *p = bs_xcalloc(1, sizeof(page_paint));
    if (p) {
        p->focus = -1;
        p->fade_end = -1;
    }
    return p;
}

static void destroy(void *state)
{
    page_paint *p = state;
    if (p)
        bs_backdrop_clear(&p->backdrop);
    free(p);
}

static const bs_model_section *the_buttons(const bs_screen_model *m, int *focus)
{
    const bs_model_section *b = bs_model_find_section(m, BS_SECTION_BUTTONS);
    *focus = -1;
    if (b && m->focus.section >= 0 && &m->sections[m->focus.section] == b)
        *focus = m->focus.item;
    return b;
}

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    page_paint *p = state;
    if (entered)
        bs_backdrop_reset(&p->backdrop); /* a page opening fades in from black, not from the last page */
    if (m->info.present)
        bs_backdrop_set_images(&p->backdrop, m->info.images);
    int focus;
    the_buttons(m, &focus);
    if (entered || p->focus < 0 || focus < 0)
        p->snap = true;
    p->focus = focus;
}

static double animations_end(const void *state, double now)
{
    const page_paint *p = state;
    double end = bs_backdrop_animations_end(&p->backdrop, now);
    if (p->fade_end > now && p->fade_end > end)
        end = p->fade_end;
    const bs_tween *tw[] = {&p->ring_x, &p->ring_w};
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    page_paint *p = state;
    bs_backdrop_draw(&p->backdrop, ctx->textures, ctx->now_ms);

    p->fade_end = -1;
    bs_info_layout layout = {
        .x = LEFT,
        .logo_bottom = LOGO_BOTTOM,
        .logo_max_w = LOGO_MAX_W,
        .logo_max_h = LOGO_MAX_H,
        .width = TEXT_W,
        .overview_lines = OVERVIEW_LINES,
        .media = true,
    };
    /* The buttons follow the overview, as in the reference, within limits
     * so a short or missing overview doesn't pull them up too far. */
    float btn_y = bs_info_area_draw(&m->info, &layout, ctx, &p->fade_end) + BTN_GAP_ABOVE;
    btn_y = btn_y < BTN_Y_MIN ? BTN_Y_MIN : btn_y > BTN_Y_MAX ? BTN_Y_MAX : btn_y;
    /* The Unplayable reason, a quiet line just above the buttons (21). */
    bs_cant_play_line(ctx, m->info.unplayable, LEFT, btn_y - 30, 30, BS_CONTENT_RIGHT - LEFT);

    int focus;
    const bs_model_section *b = the_buttons(m, &focus);
    if (!b)
        return;
    float xs[MAX_BUTTONS], ws[MAX_BUTTONS];
    float x = LEFT;
    size_t count = b->item_count < MAX_BUTTONS ? b->item_count : MAX_BUTTONS;
    for (size_t i = 0; i < count; i++) {
        const bs_model_item *item = &b->items[i];
        const char *label = item->lines[0] ? item->lines[0] : "";
        float w = bs_text_width(ctx->text, BS_FONT_MEDIUM, BTN_LABEL, label) + 2 * BTN_PAD;
        if (w < BTN_MIN_W)
            w = BTN_MIN_W;
        xs[i] = x;
        ws[i] = w;
        bs_rect r = {x, btn_y, w, BTN_H};
        bs_hit_item(m, b, (int)i, r);
        bs_color text = BS_COLOR_TEXT;
        if (item->primary && !item->disabled) {
            bs_gfx_rrect(r, BTN_RADIUS, bs_accent(), bs_accent()); /* flat, as every button */
            text = bs_accent_on();
        } else {
            bs_gfx_rrect(r, BTN_RADIUS, (bs_color){0.14f, 0.14f, 0.16f, 0.88f}, (bs_color){0.14f, 0.14f, 0.16f, 0.88f});
            if (item->disabled)
                text = BS_COLOR_TEXT_DIM;
        }
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, BTN_LABEL, label);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, BTN_LABEL, x + (w - lw) / 2, btn_y + BTN_H / 2 + 13, label, text);
        x += w + BTN_GAP;
    }
    if (focus < 0 || (size_t)focus >= count || b->items[focus].disabled)
        return;
    if (p->snap) {
        bs_tween_snap(&p->ring_x, xs[focus]);
        bs_tween_snap(&p->ring_w, ws[focus]);
        p->snap = false;
    } else {
        bs_tween_retarget(&p->ring_x, xs[focus], ctx->now_ms, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&p->ring_w, ws[focus], ctx->now_ms, BS_FOCUS_SLIDE_MS);
    }
    bs_rect ring = {(float)bs_tween_value(&p->ring_x, ctx->now_ms) - RING_GAP, btn_y - RING_GAP,
                    (float)bs_tween_value(&p->ring_w, ctx->now_ms) + 2 * RING_GAP, BTN_H + 2 * RING_GAP};
    bs_gfx_ring(ring, BTN_RADIUS + RING_GAP, 4, 0, bs_accent());
}

const bs_painter bs_painter_movie_page = {
    .name = "movie_page",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
