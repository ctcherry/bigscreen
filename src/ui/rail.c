#include "core/util.h"
#include "ui/hit.h"
#include "ui/rail.h"

#include <stdlib.h>

#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/icons.h"
#include "ui/rail_layout.h"
#include "ui/tween.h"

/* Canvas units. Everything across is placed from the icon column's centre,
 * the left side column (grid_layout.h), so the rail moves as one piece. The
 * bar and the ring are placed by rail_layout.h. */
#define ICON_CX BS_RAIL_ICON_CX
#define ICON_FIRST_CY 120.0f
#define ICON_PITCH BS_RAIL_PITCH
#define ROW_X BS_RAIL_ROW_X
#define ROW_W BS_RAIL_ROW_W
#define ROW_H BS_RAIL_ROW_H
#define LABEL_X (ICON_CX + 54.0f)
#define LABEL_SIZE 36.0f
#define DRAWER_W (ROW_X + ROW_W + 42.0f) /* solid part, behind the labels */
#define DRAWER_FADE_W 220.0f              /* then a fade into the content */
#define MOVE_MS 120.0

struct bs_rail_paint {
    bool seen;
    bs_tween expand; /* 0 collapsed .. 1 open */
    bs_tween bar_y;  /* centre of the current-section bar */
    bs_tween ring_y; /* centre of the focus ring's row */
};

bs_rail_paint *bs_rail_paint_create(void) { return bs_xcalloc(1, sizeof(bs_rail_paint)); }
void bs_rail_paint_destroy(bs_rail_paint *p) { free(p); }

/* The "N notices" entry (index BS_RAIL_ENTRY_COUNT) sits alone at the bottom. */
#define NOTICES_CY 976.0f

static float entry_cy(int entry)
{
    return entry >= BS_RAIL_ENTRY_COUNT ? NOTICES_CY : ICON_FIRST_CY + ICON_PITCH * (float)entry;
}

void bs_rail_paint_update(bs_rail_paint *p, const bs_screen_model *model, double now_ms)
{
    const bs_model_rail *r = &model->rail;
    double open = r->expanded ? 1 : 0;
    double cy = entry_cy(r->current);
    if (!p->seen) {
        p->seen = true;
        bs_tween_snap(&p->expand, open);
        bs_tween_snap(&p->bar_y, cy);
        bs_tween_snap(&p->ring_y, entry_cy(r->focus_entry >= 0 ? r->focus_entry : r->current));
        return;
    }
    bs_tween_retarget(&p->expand, open, now_ms, BS_RAIL_EXPAND_MS);
    bs_tween_retarget(&p->bar_y, cy, now_ms, MOVE_MS);
    if (r->focus_entry >= 0)
        bs_tween_retarget(&p->ring_y, entry_cy(r->focus_entry), now_ms, MOVE_MS);
    else if (!bs_tween_active(&p->ring_y, now_ms))
        bs_tween_snap(&p->ring_y, entry_cy(r->current)); /* next opening starts on the current section */
}

double bs_rail_paint_animations_end(const bs_rail_paint *p, double now_ms)
{
    const bs_tween *tw[] = {&p->expand, &p->bar_y, &p->ring_y};
    double end = -1;
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now_ms) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

/* ---- Icons (icons.h: one coverage shape each, on whole pixels) -------------- */

static void draw_icon(int entry, float cx, float cy, bs_color c)
{
    if (entry >= BS_RAIL_ENTRY_COUNT) {
        /* A quiet accent dot: there is something to read, nothing urgent. */
        bs_gfx_rrect((bs_rect){cx - 9, cy - 9, 18, 18}, 9, c, c);
        return;
    }
    static const bs_icon icons[BS_RAIL_ENTRY_COUNT] = {
        [BS_RAIL_HOME] = BS_ICON_HOME,
        [BS_RAIL_MOVIES] = BS_ICON_MOVIES,
        [BS_RAIL_SERIES] = BS_ICON_SERIES,
        [BS_RAIL_SEARCH] = BS_ICON_SEARCH,
    };
    bs_icon_draw(icons[entry], cx, cy, 1, c);
}

/* ---- Drawing ------------------------------------------------------------------ */

static bs_color with_alpha(bs_color c, float a)
{
    c.a *= a;
    return c;
}

static float expanded(const bs_rail_paint *p, double now_ms)
{
    float t = (float)bs_tween_value(&p->expand, now_ms);
    return t < 0 ? 0 : t > 1 ? 1 : t;
}

static bs_rect panel_rect(float t)
{
    float x = -(DRAWER_W + DRAWER_FADE_W) * (1 - t);
    return (bs_rect){x - 40, -20, DRAWER_W + 40, BS_CANVAS_H + 40};
}

bool bs_rail_paint_panel(const bs_rail_paint *p, double now_ms, bs_rect *panel)
{
    float t = expanded(p, now_ms);
    if (t <= 0.001f)
        return false;
    *panel = panel_rect(t);
    return true;
}

void bs_rail_paint_draw(bs_rail_paint *p, const bs_screen_model *model, bs_text *text, double now_ms)
{
    const bs_model_rail *r = &model->rail;
    float t = expanded(p, now_ms);

    /* The drawer slides out from the left edge over the content. */
    if (t > 0.001f) {
        /* A solid panel behind the labels, then a soft fade into the
         * content rather than a hard edge across the cards. */
        float x = -(DRAWER_W + DRAWER_FADE_W) * (1 - t);
        bs_color shade = {0.03f, 0.03f, 0.036f, 1};
        bs_gfx_rrect(panel_rect(t), 0, shade, shade);
        bs_gfx_hgradient((bs_rect){x + DRAWER_W - 2, -20, DRAWER_FADE_W + 2, BS_CANVAS_H + 40}, shade,
                         with_alpha(shade, 0));
    }

    /* The accent bar marks the current section whether collapsed or open;
     * the open rail's focus ring starts clear of it, and on the bar's row
     * the bar shortens to fit inside the ring's straight side (rail_layout.h). */
    bs_rail_marks m = bs_rail_marks_at((float)bs_tween_value(&p->bar_y, now_ms),
                                       (float)bs_tween_value(&p->ring_y, now_ms), r->focus_entry >= 0, t);
    bs_gfx_rrect(m.bar, BS_RAIL_BAR_W / 2, bs_accent(), bs_accent());
    if (m.ring_shown) {
        bs_color fill = {1, 1, 1, 0.07f * t};
        bs_gfx_rrect(m.ring, BS_RAIL_RING_RADIUS, fill, fill);
        bs_gfx_ring(m.ring, BS_RAIL_RING_RADIUS, BS_RAIL_RING_WIDTH, BS_RAIL_RING_GLOW, with_alpha(bs_accent(), t));
    }

    /* Every icon, then every label: the icons share one texture and the
     * labels another, so drawing them in turn would flush at each. */
    int entries = BS_RAIL_ENTRY_COUNT + (model->notices.label ? 1 : 0);
    for (int i = 0; i < entries; i++) {
        float cy = entry_cy(i);
        /* The icon's strip while collapsed, the whole row while open. */
        float hit_w = t > 0.5f ? ROW_X + ROW_W : BS_SIDE_EDGE;
        bs_hit_rail(i, (bs_rect){0, cy - ROW_H / 2, hit_w, ROW_H});
        bool notices = i == BS_RAIL_ENTRY_COUNT;
        bool lit = i == r->current || i == r->focus_entry;
        draw_icon(i, ICON_CX, cy, bs_rail_icon_color_of(model->accent, notices, lit));
    }
    if (t <= 0.05f)
        return;
    for (int i = 0; i < entries; i++) {
        float cy = entry_cy(i);
        const char *label = i == BS_RAIL_ENTRY_COUNT ? model->notices.label : r->labels[i];
        if (label)
            bs_text_draw(text, i == r->focus_entry ? BS_FONT_SEMIBOLD : BS_FONT_MEDIUM, LABEL_SIZE, LABEL_X,
                         cy + LABEL_SIZE * 0.36f, label,
                         with_alpha(bs_rail_label_color_of(i == r->current || i == r->focus_entry), t));
    }
}
