/*
 * The track picker, drawn like the Menu: over the dimmed screen beneath, a
 * heading, then each section (with its own heading when there are two) as a
 * column of dark rounded rows with the amber ring sliding between them. The
 * selected entry (Auto, or the track playing now) has an amber dot; a
 * remembered pick also has "Chosen" in amber at the row's right end
 * (ticket 50). A long list scrolls to keep the
 * focused row in view. Reads only the model's overlay part.
 */
#include <stdlib.h>

#include "ui/accent.h"
#include "ui/hit.h"
#include "ui/gfx.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define ROW_W 900.0f
#define ROW_H 72.0f
#define ROW_GAP 10.0f
#define RADIUS 16.0f
#define LABEL 34.0f
#define TITLE 52.0f
#define HEADING 30.0f
#define HEADING_H 64.0f /* a section heading and the gap under it */
#define SECTION_GAP 22.0f
#define TITLE_BASELINE 130.0f
#define LIST_TOP 170.0f
#define LIST_BOTTOM 990.0f
#define SCRIM_SOFT 120.0f
#define DOT 16.0f
#define BADGE 28.0f /* "Chosen" */

typedef struct picker_paint {
    bs_tween ring_y;  /* content coordinates, from the list's top */
    bs_tween scroll;
} picker_paint;

static void *create(void) { return calloc(1, sizeof(picker_paint)); }
static void destroy(void *state) { free(state); }

/* The top of row `item` of section `section`, from the list's top. */
static float row_top(const bs_screen_model *m, int section, int item)
{
    float y = 0;
    for (int k = 0; k <= section && k < (int)m->overlay.section_count; k++) {
        const bs_model_section *s = &m->overlay.sections[k];
        if (s->title)
            y += HEADING_H;
        if (k == section)
            return y + (float)item * (ROW_H + ROW_GAP);
        y += (float)s->item_count * (ROW_H + ROW_GAP) + SECTION_GAP;
    }
    return y;
}

static float list_height(const bs_screen_model *m)
{
    float y = 0;
    for (size_t k = 0; k < m->overlay.section_count; k++) {
        const bs_model_section *s = &m->overlay.sections[k];
        y += (s->title ? HEADING_H : 0) + (float)s->item_count * (ROW_H + ROW_GAP) + SECTION_GAP;
    }
    return y - SECTION_GAP - ROW_GAP;
}

/* The scroll that keeps the focused row inside the window. */
static double scroll_for(const bs_screen_model *m, double current)
{
    float window = LIST_BOTTOM - LIST_TOP;
    float total = list_height(m);
    if (total <= window || m->overlay.focus.section < 0)
        return 0;
    float top = row_top(m, m->overlay.focus.section, m->overlay.focus.item);
    double s = current;
    if (top - s < 0)
        s = top - (m->overlay.focus.item == 0 ? HEADING_H : 0);
    if (top + ROW_H - s > window)
        s = top + ROW_H - window;
    if (s < 0)
        s = 0;
    if (s > total - window)
        s = total - window;
    return s;
}

static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    picker_paint *p = state;
    bs_focus f = m->overlay.focus;
    double y = f.section >= 0 ? row_top(m, f.section, f.item) : 0;
    double scroll = scroll_for(m, entered ? 0 : bs_tween_value(&p->scroll, now));
    if (entered) {
        bs_tween_snap(&p->ring_y, y);
        bs_tween_snap(&p->scroll, scroll);
    } else {
        bs_tween_retarget(&p->ring_y, y, now, BS_FOCUS_SLIDE_MS);
        bs_tween_retarget(&p->scroll, scroll, now, BS_FOCUS_SLIDE_MS);
    }
}

static double animations_end(const void *state, double now)
{
    const picker_paint *p = state;
    double end = -1;
    if (bs_tween_active(&p->ring_y, now))
        end = bs_tween_end_ms(&p->ring_y);
    if (bs_tween_active(&p->scroll, now) && bs_tween_end_ms(&p->scroll) > end)
        end = bs_tween_end_ms(&p->scroll);
    return end;
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    picker_paint *p = state;
    float x = (BS_CANVAS_W - ROW_W) / 2;
    double scroll = bs_tween_value(&p->scroll, ctx->now_ms);
    float visible = list_height(m) < LIST_BOTTOM - LIST_TOP ? list_height(m) : LIST_BOTTOM - LIST_TOP;
    float scrim_top = TITLE_BASELINE - 90;
    float scrim_bottom = LIST_TOP + visible + 40;
    bs_gfx_soft_rect((bs_rect){x - 160 - SCRIM_SOFT, scrim_top - SCRIM_SOFT, ROW_W + 2 * (160 + SCRIM_SOFT),
                               scrim_bottom - scrim_top + 2 * SCRIM_SOFT},
                     SCRIM_SOFT * 2, SCRIM_SOFT, (bs_color){0, 0, 0, 0.88f});
    if (m->overlay.title)
        bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, TITLE, x, TITLE_BASELINE, ROW_W, 60, 1, BS_ALIGN_CENTER,
                             m->overlay.title, BS_COLOR_TEXT);
    bs_rect window = {0, LIST_TOP - 6, BS_CANVAS_W, LIST_BOTTOM - LIST_TOP + 12};
    bs_gfx_clip(&window);
    bs_hit_clip(&window);
    for (size_t k = 0; k < m->overlay.section_count; k++) {
        const bs_model_section *s = &m->overlay.sections[k];
        float base = row_top(m, (int)k, 0);
        if (s->title)
            bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, HEADING, x + 8, LIST_TOP + base - 22 - (float)scroll, s->title,
                         BS_COLOR_TEXT_DIM);
        for (size_t i = 0; i < s->item_count; i++) {
            float y = LIST_TOP + row_top(m, (int)k, (int)i) - (float)scroll;
            if (y + ROW_H < LIST_TOP - 10 || y > LIST_BOTTOM + 10)
                continue;
            bs_rect r = {x, y, ROW_W, ROW_H};
            if (y >= LIST_TOP - 6 && y + ROW_H <= LIST_BOTTOM + 6) /* inside the scrolling window */
                bs_hit_item(m, s, (int)i, r);
            bs_gfx_rrect(r, RADIUS, (bs_color){0.17f, 0.17f, 0.19f, 1}, (bs_color){0.11f, 0.11f, 0.13f, 1});
            const bs_model_item *item = &s->items[i];
            const char *label = item->lines[0] ? item->lines[0] : "";
            float tx = r.x + 56;
            if (item->selected)
                bs_gfx_rrect((bs_rect){r.x + 24, r.y + (ROW_H - DOT) / 2, DOT, DOT}, DOT / 2, bs_accent(),
                             bs_accent());
            float badge_w = 0;
            if (item->badge) {
                badge_w = bs_text_width(ctx->text, BS_FONT_SEMIBOLD, BADGE, item->badge);
                bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, BADGE, r.x + ROW_W - 32 - badge_w, r.y + ROW_H / 2 + 10,
                             item->badge, bs_accent());
                badge_w += 32;
            }
            bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, LABEL, tx, r.y + ROW_H / 2 + 12, ROW_W - 80 - badge_w, 40,
                                 1, BS_ALIGN_LEFT, label, BS_COLOR_TEXT);
        }
    }
    /* The ring in the window grown by its reach (ticket 39): the rows are
     * cut at the window's edge as they scroll under the title, but the
     * first and last rows' glow runs past it. */
    if (m->overlay.focus.section >= 0 && m->overlay.focus.item >= 0) {
        bs_rect reach = bs_rect_outset(window, BS_FOCUS_REACH);
        bs_gfx_clip(&reach);
        bs_hit_clip(&reach);
        float y = LIST_TOP + (float)bs_tween_value(&p->ring_y, ctx->now_ms) - (float)scroll;
        bs_rect r = {x - BS_RING_GAP, y - BS_RING_GAP, ROW_W + 2 * BS_RING_GAP, ROW_H + 2 * BS_RING_GAP};
        bs_gfx_ring(r, RADIUS + BS_RING_GAP, BS_RING_WIDTH, BS_RING_GLOW, bs_accent());
    }
    bs_gfx_clip(NULL);
    bs_hit_clip(NULL);
}

const bs_painter bs_painter_track_picker = {
    .name = "track_picker",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
