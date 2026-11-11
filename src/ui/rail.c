#include "ui/hit.h"
#include "ui/rail.h"

#include <math.h>
#include <stdlib.h>

#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/tween.h"

/* Canvas units. Everything across is placed from the icon column's centre,
 * the left side column (grid_layout.h), so the rail moves as one piece. */
#define ICON_CX BS_SIDE_CX
#define ICON_FIRST_CY 120.0f
#define ICON_PITCH 104.0f
#define STROKE 3.2f
#define BAR_X (ICON_CX - 34.0f) /* the current-section bar, left of the icon */
#define BAR_W 5.0f
#define BAR_H 64.0f
#define ROW_X (BAR_X - 2.0f) /* the open rail's focus ring */
#define ROW_W 276.0f
#define ROW_H 76.0f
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

bs_rail_paint *bs_rail_paint_create(void) { return calloc(1, sizeof(bs_rail_paint)); }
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

/* ---- Icons: polylines in a box about 36 units square ------------------------ */

typedef struct pt {
    float x, y;
} pt;

static void polyline(float cx, float cy, const pt *pts, int n, bs_color c)
{
    for (int i = 0; i + 1 < n; i++)
        bs_gfx_line(cx + pts[i].x, cy + pts[i].y, cx + pts[i + 1].x, cy + pts[i + 1].y, STROKE, c);
}

static void icon_home(float cx, float cy, bs_color c)
{
    const pt roof[] = {{-16, -1}, {0, -15}, {16, -1}};
    const pt walls[] = {{-11, -3}, {-11, 15}, {-3.5f, 15}, {-3.5f, 5}, {3.5f, 5}, {3.5f, 15}, {11, 15}, {11, -3}};
    polyline(cx, cy, roof, 3, c);
    polyline(cx, cy, walls, 8, c);
}

static void icon_movies(float cx, float cy, bs_color c)
{
    const pt frame[] = {{-15, -15}, {15, -15}, {15, 15}, {-15, 15}, {-15, -15}};
    polyline(cx, cy, frame, 5, c);
    bs_gfx_line(cx - 8, cy - 15, cx - 8, cy + 15, STROKE, c);
    bs_gfx_line(cx + 8, cy - 15, cx + 8, cy + 15, STROKE, c);
    for (int i = -1; i <= 1; i++) {
        float y = cy + 8.0f * (float)i;
        bs_gfx_line(cx - 15, y, cx - 8, y, STROKE, c);
        bs_gfx_line(cx + 8, y, cx + 15, y, STROKE, c);
    }
}

static void icon_series(float cx, float cy, bs_color c)
{
    const pt body[] = {{-17, -7}, {17, -7}, {17, 15}, {-17, 15}, {-17, -7}};
    const pt antenna[] = {{-8, -16}, {0, -8}, {8, -16}};
    polyline(cx, cy, body, 5, c);
    polyline(cx, cy, antenna, 3, c);
}

static void icon_search(float cx, float cy, bs_color c)
{
    const float r = 11, ox = -3, oy = -3;
    const int segs = 24;
    for (int i = 0; i < segs; i++) {
        float a0 = 6.2831853f * (float)i / segs, a1 = 6.2831853f * (float)(i + 1) / segs;
        bs_gfx_line(cx + ox + r * cosf(a0), cy + oy + r * sinf(a0), cx + ox + r * cosf(a1), cy + oy + r * sinf(a1),
                    STROKE, c);
    }
    bs_gfx_line(cx + 5.5f, cy + 5.5f, cx + 15, cy + 15, STROKE, c);
}

static void draw_icon(int entry, float cx, float cy, bs_color c)
{
    if (entry >= BS_RAIL_ENTRY_COUNT) {
        /* A quiet amber dot: there is something to read, nothing urgent. */
        bs_gfx_rrect((bs_rect){cx - 9, cy - 9, 18, 18}, 9, c, c);
        return;
    }
    switch (entry) {
    case BS_RAIL_HOME:
        icon_home(cx, cy, c);
        break;
    case BS_RAIL_MOVIES:
        icon_movies(cx, cy, c);
        break;
    case BS_RAIL_SERIES:
        icon_series(cx, cy, c);
        break;
    default:
        icon_search(cx, cy, c);
        break;
    }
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

    /* The amber bar marks the current section whether collapsed or open. */
    float bar_cy = (float)bs_tween_value(&p->bar_y, now_ms);
    bs_gfx_rrect((bs_rect){BAR_X, bar_cy - BAR_H / 2, BAR_W, BAR_H}, BAR_W / 2, bs_accent(), bs_accent());

    if (t > 0.001f && r->focus_entry >= 0) {
        float ring_cy = (float)bs_tween_value(&p->ring_y, now_ms);
        bs_rect row = {ROW_X, ring_cy - ROW_H / 2, ROW_W, ROW_H};
        bs_gfx_rrect(row, 18, (bs_color){1, 1, 1, 0.07f * t}, (bs_color){1, 1, 1, 0.07f * t});
        bs_gfx_ring(row, 18, 3.5f, 8, with_alpha(bs_accent(), t));
    }

    int entries = BS_RAIL_ENTRY_COUNT + (model->notices.label ? 1 : 0);
    for (int i = 0; i < entries; i++) {
        float cy = entry_cy(i);
        /* The icon's strip while collapsed, the whole row while open. */
        float hit_w = t > 0.5f ? ROW_X + ROW_W : BS_SIDE_EDGE;
        bs_hit_rail(i, (bs_rect){0, cy - ROW_H / 2, hit_w, ROW_H});
        bool notices = i == BS_RAIL_ENTRY_COUNT;
        bool lit = i == r->current || i == r->focus_entry;
        bs_color c = notices ? bs_accent() : lit ? BS_COLOR_TEXT : (bs_color){0.94f, 0.92f, 0.88f, 0.6f};
        draw_icon(i, ICON_CX, cy, c);
        const char *label = notices ? model->notices.label : r->labels[i];
        if (t > 0.05f && label)
            bs_text_draw(text, i == r->focus_entry ? BS_FONT_SEMIBOLD : BS_FONT_MEDIUM, LABEL_SIZE, LABEL_X,
                         cy + LABEL_SIZE * 0.36f, label,
                         with_alpha(i == r->focus_entry ? BS_COLOR_TEXT : (bs_color){0.94f, 0.92f, 0.88f, 0.75f}, t));
    }
}
