/*
 * The Series page (visual reference A-series-detail): the backdrop full
 * screen (backdrop.h, as the Movie page), the information area top left
 * (clearlogo or styled title, then "2025 · 3 Seasons · TV-14 · ★ 8.1" and
 * the Follow State tag), the main button (filled amber when it can play,
 * dark and dimmed when it names a missing or unaired Episode), the Season
 * tabs with an amber bar under the selected one, and the text-first Episode
 * list: number, title, air date (or "Missing" / "Airs 14 Nov", dimmed),
 * runtime, and an amber tick, an amber Resume Point bar, or an empty circle.
 *
 * One amber focus ring slides between the button, the tabs and the rows;
 * the list scrolls to keep the focused row in view.
 *
 * Media Facts: each row with a measured file carries its line ("4K ·
 * HDR10 · Atmos") between the air date and the runtime, and a flat panel
 * top right describes the Episode focus is on (or the main button plays):
 * its number and title, air date and runtime, overview, and the file's
 * badges and details line. On the tabs the panel isn't drawn.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/art_boxes.h"
#include "ui/hit.h"
#include "ui/backdrop.h"
#include "ui/cards.h"
#include "ui/gfx.h"
#include "ui/grid_layout.h"
#include "ui/icons.h"
#include "ui/info_area.h"
#include "ui/list_scroll.h"
#include "ui/page_layout.h"
#include "ui/screens/painter.h"
#include "ui/tween.h"

#define LEFT BS_CONTENT_LEFT   /* content edge, beside the rail (ticket 29) */
#define RIGHT BS_CONTENT_RIGHT /* the list's right edge, the grids' mirror */
#define LOGO_BOTTOM 196.0f
#define LOGO_MAX_W BS_ART_BOX_SERIES_LOGO_W
#define LOGO_MAX_H BS_ART_BOX_SERIES_LOGO_H
#define TEXT_W 1100.0f
#define BTN_Y 300.0f
#define BTN_H 86.0f
#define BTN_PAD 44.0f
#define BTN_MIN_W 220.0f
#define BTN_RADIUS 16.0f
#define BTN_LABEL 36.0f
#define TABS_BASELINE 474.0f
#define TAB_SIZE 38.0f
#define TAB_GAP 76.0f
#define TAB_BAR_Y 498.0f
#define TAB_PAD 22.0f /* a tab's ring and hit area past its text */
#define TABS_LEFT (LEFT + TAB_PAD) /* so the first tab's ring rests on the content edge */
#define LIST_TOP 520.0f   /* the divider under the tabs */
#define LIST_BOTTOM 1050.0f
#define ROW_H 82.0f
#define ROW_TEXT 36.0f
#define ROW_DIM_TEXT 33.0f
/* A row runs across the content, its ring outside it as the posters'
 * (clear of the rail); its columns are placed from its edges. */
#define ROW_LEFT LEFT
#define COL_NUMBER (ROW_LEFT + 46.0f)
#define COL_TITLE (ROW_LEFT + 152.0f)
#define COL_DATE (ROW_LEFT + 742.0f)
#define COL_MEDIA (ROW_LEFT + 982.0f) /* Media Facts' row line */
#define COL_RUNTIME (ROW_LEFT + 1302.0f)
#define ROW_MEDIA_TEXT 30.0f
/* The Episode panel (Media Facts), top right, clear of the logo and the
 * main button, above the tabs. */
#define PANEL_X 1040.0f
#define PANEL_Y 64.0f
#define PANEL_BOTTOM_MAX 430.0f
#define PANEL_PAD 30.0f
#define PANEL_RADIUS 18.0f
#define PANEL_HEADING 32.0f
#define PANEL_META 26.0f
#define PANEL_OVERVIEW 26.0f
#define PANEL_OVERVIEW_LINE 36.0f
#define PANEL_MEDIA 24.0f
#define COL_MARK (RIGHT - 104.0f) /* centre: a Resume Point bar ends inside the row */
#define RING_GAP 5.0f
#define RING_RADIUS 16.0f
#define MAX_TABS 64 /* laid out at a time, around the selected one (US-19) */
#define TAB_MARGIN 16 /* tabs kept laid out either side of the selected one */
#define FADE_H 70.0f /* the list fades out over this at the bottom edge */

typedef struct page_paint {
    bs_backdrop backdrop;
    bool snap;
    bs_tween ring_x, ring_y, ring_w, ring_h;
    bs_tween scroll;     /* list scroll, in rows' canvas units */
    bs_tween tab_scroll; /* how far the tabs have slid left, from tab_lo's left */
    int tab_lo;          /* the first tab laid out (bs_tab_window) */
    double fade_end;
    bool has_ring;
} page_paint;

static void *create(void)
{
    page_paint *p = bs_xcalloc(1, sizeof(page_paint));
    if (p)
        p->fade_end = -1;
    return p;
}

static void destroy(void *state)
{
    page_paint *p = state;
    if (p)
        bs_backdrop_clear(&p->backdrop);
    free(p);
}

typedef struct sections {
    const bs_model_section *buttons, *tabs, *list;
    int focus_kind; /* -1, or the bs_section_kind focused */
    int focus_item;
} sections;

static sections find(const bs_screen_model *m)
{
    sections s = {
        .buttons = bs_model_find_section(m, BS_SECTION_BUTTONS),
        .tabs = bs_model_find_section(m, BS_SECTION_TABS),
        .list = bs_model_find_section(m, BS_SECTION_EPISODE_LIST),
        .focus_kind = -1,
        .focus_item = -1,
    };
    if (m->focus.section >= 0 && (size_t)m->focus.section < m->section_count) {
        s.focus_kind = (int)m->sections[m->focus.section].kind;
        s.focus_item = m->focus.item;
    }
    return s;
}

static int visible_rows(void) { return (int)((LIST_BOTTOM - LIST_TOP) / ROW_H); }

#define LIST_Y (LIST_TOP + 12) /* the first row's resting top */


static void update(void *state, const bs_screen_model *m, double now, bool entered)
{
    page_paint *p = state;
    if (entered)
        bs_backdrop_reset(&p->backdrop);
    if (m->info.present)
        bs_backdrop_set_images(&p->backdrop, m->info.images);
    sections s = find(m);
    int count = s.list ? (int)s.list->item_count : 0;
    /* Rows: keys keep focus a row clear of the window's edge; the pointer
     * moves nothing while the row shows whole (US-2). All from where the
     * list is heading, not its mid-flight value (US-10). */
    bs_list_focus where = s.focus_kind == BS_SECTION_EPISODE_LIST ? BS_LIST_FOCUS_ROW
                          : s.focus_kind == BS_SECTION_TABS        ? BS_LIST_FOCUS_ABOVE
                                                                   : BS_LIST_FOCUS_ELSEWHERE;
    float target = bs_list_scroll_target(&p->scroll, where, s.focus_item, count, visible_rows(), ROW_H,
                                         BS_CANVAS_H - LIST_Y, m->focus_by_pointer);
    if (entered) {
        /* Opening on a row (e.g. a missing main button): start with it in view. */
        target = s.focus_kind == BS_SECTION_EPISODE_LIST
                     ? bs_list_scroll_for_focus(0, s.focus_item, count, visible_rows(), ROW_H)
                     : 0;
        bs_tween_snap(&p->scroll, target);
        p->snap = true;
    } else if (target != (float)p->scroll.to) {
        bs_tween_retarget(&p->scroll, target, now, BS_FOCUS_SLIDE_MS);
    }
    if (!p->has_ring)
        p->snap = true;
}

static double animations_end(const void *state, double now)
{
    const page_paint *p = state;
    double end = bs_backdrop_animations_end(&p->backdrop, now);
    if (p->fade_end > now && p->fade_end > end)
        end = p->fade_end;
    const bs_tween *tw[] = {&p->ring_x, &p->ring_y, &p->ring_w, &p->ring_h, &p->scroll, &p->tab_scroll};
    for (size_t i = 0; i < sizeof tw / sizeof tw[0]; i++)
        if (bs_tween_active(tw[i], now) && bs_tween_end_ms(tw[i]) > end)
            end = bs_tween_end_ms(tw[i]);
    return end;
}

/* "S1·E1–E2" -> "1–2", "S2·E5" -> "5". */
static void episode_number(const char *code, char *buf, size_t size)
{
    const char *e = code ? strstr(code, "·E") : NULL;
    buf[0] = 0;
    if (!e)
        return;
    e += strlen("·E");
    size_t n = 0;
    while (*e && n + 1 < size) {
        if (*e == 'E' && n >= 3 && strncmp(buf + n - 3, "–", 3) == 0) {
            e++;
            continue;
        }
        buf[n++] = *e++;
    }
    buf[n] = 0;
}

static void draw_mark(const bs_model_item *item, float cy)
{
    if (item->disabled)
        return;
    if (item->unplayable) { /* ticket 21: in place of the watch mark */
        bs_cant_play_glyph(COL_MARK, cy, 32, BS_COLOR_CANT_PLAY);
    } else if (item->watched) {
        bs_icon_draw(BS_ICON_TICK_LARGE, COL_MARK, cy, 1, bs_accent());
    } else if (item->progress > 0) {
        float w = 180, h = 10, x = COL_MARK - w / 2;
        float f = item->progress > 1 ? 1 : (float)item->progress;
        bs_color track = {0.94f, 0.92f, 0.88f, 0.22f};
        bs_gfx_rrect((bs_rect){x, cy - h / 2, w, h}, h / 2, track, track);
        float fw = w * f < h ? h : w * f;
        bs_gfx_rrect((bs_rect){x, cy - h / 2, fw, h}, h / 2, bs_accent(), bs_accent());
    } else {
        float d = 30;
        bs_gfx_ring((bs_rect){COL_MARK - d / 2, cy - d / 2, d, d}, d / 2, 3, 0, BS_COLOR_TEXT);
    }
}

static void draw_row(bs_paint_ctx *ctx, const bs_model_item *item, float top)
{
    float base = top + ROW_H / 2 + 13;
    bs_color text = item->disabled ? BS_COLOR_TEXT_DIM : BS_COLOR_TEXT;
    char number[32];
    episode_number(item->lines[0], number, sizeof number);
    bs_text_draw(ctx->text, BS_FONT_SEMIBOLD, ROW_TEXT, COL_NUMBER, base, number, text);
    if (item->lines[1])
        bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, ROW_TEXT, COL_TITLE, base, COL_DATE - COL_TITLE - 40,
                             ROW_H, 1, BS_ALIGN_LEFT, item->lines[1], text);
    if (item->lines[2])
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, ROW_DIM_TEXT, COL_DATE, base, item->lines[2],
                     item->disabled ? BS_COLOR_TEXT_DIM : BS_COLOR_TEXT);
    if (item->media)
        bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, ROW_MEDIA_TEXT, COL_MEDIA, base, COL_RUNTIME - COL_MEDIA - 30,
                             ROW_H, 1, BS_ALIGN_LEFT, item->media, BS_COLOR_TEXT_DIM);
    if (item->runtime_min > 0) {
        char rt[32];
        snprintf(rt, sizeof rt, "%d min", item->runtime_min);
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, ROW_DIM_TEXT, COL_RUNTIME, base, rt, text);
    }
    draw_mark(item, top + ROW_H / 2);
}

/* The Episode panel (Media Facts): laid out top down, then drawn over its
 * own flat background sized to what it holds. */
static void draw_episode_panel(bs_paint_ctx *ctx, const bs_model_info *info)
{
    if (!info->present || !info->episode.present)
        return;
    float x = PANEL_X + PANEL_PAD, w = RIGHT - PANEL_X - 2 * PANEL_PAD;
    float y = PANEL_Y + PANEL_PAD + PANEL_HEADING * 0.8f;
    /* Where each part's baseline falls. */
    float heading_y = y;
    y += PANEL_META + 18;
    float meta_y = info->episode.meta ? y : 0;
    if (info->episode.meta)
        y += PANEL_META * 0.5f;
    bool badges = info->media_badges[0] != NULL, media = info->media && info->media[0];
    float tail = (badges ? PANEL_MEDIA * 1.55f + 20 : 0) + (media ? PANEL_MEDIA + 16 : 0);
    float overview_y = 0;
    int overview_lines = 0;
    if (info->episode.overview && info->episode.overview[0]) {
        overview_y = y + PANEL_OVERVIEW + 14;
        float room = PANEL_BOTTOM_MAX - PANEL_PAD - tail - overview_y;
        overview_lines = room < 0 ? 0 : 1 + (int)(room / PANEL_OVERVIEW_LINE);
        if (overview_lines > 4)
            overview_lines = 4;
    }
    int drawn_lines = 0;
    if (overview_lines > 0) {
        drawn_lines = bs_text_wrapped_lines(ctx->text, BS_FONT_REGULAR, PANEL_OVERVIEW, w, overview_lines,
                                            info->episode.overview);
        y = overview_y + PANEL_OVERVIEW_LINE * (float)(drawn_lines > 0 ? drawn_lines - 1 : 0) + PANEL_OVERVIEW * 0.3f;
    }
    float badge_y = 0, media_y = 0;
    if (badges) {
        y += PANEL_MEDIA * 1.55f + 14;
        badge_y = y - PANEL_MEDIA * 0.2f;
    }
    if (media) {
        y += PANEL_MEDIA + 16;
        media_y = y;
    }
    float bottom = y + PANEL_PAD;
    bs_color bg = {0.06f, 0.06f, 0.07f, 0.80f};
    bs_gfx_rrect((bs_rect){PANEL_X, PANEL_Y, RIGHT - PANEL_X, bottom - PANEL_Y}, PANEL_RADIUS, bg, bg);
    bs_text_draw_wrapped(ctx->text, BS_FONT_SEMIBOLD, PANEL_HEADING, x, heading_y, w, 0, 1, BS_ALIGN_LEFT,
                         info->episode.heading, BS_COLOR_TEXT);
    if (info->episode.meta)
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, PANEL_META, x, meta_y, info->episode.meta, BS_COLOR_TEXT_DIM);
    if (drawn_lines > 0)
        bs_text_draw_wrapped(ctx->text, BS_FONT_REGULAR, PANEL_OVERVIEW, x, overview_y, w, PANEL_OVERVIEW_LINE,
                             overview_lines, BS_ALIGN_LEFT, info->episode.overview, BS_COLOR_TEXT);
    if (badges)
        bs_media_badges_draw(info, ctx, x, badge_y, PANEL_MEDIA);
    if (media)
        bs_text_draw_wrapped(ctx->text, BS_FONT_MEDIUM, PANEL_MEDIA, x, media_y, w, 0, 1, BS_ALIGN_LEFT, info->media,
                             BS_COLOR_TEXT_DIM);
}

/* Moves (or snaps) the focus ring to `r`. */
static void ring_to(page_paint *p, bs_rect r, double now)
{
    bs_tween *tw[] = {&p->ring_x, &p->ring_y, &p->ring_w, &p->ring_h};
    float v[] = {r.x, r.y, r.w, r.h};
    for (int i = 0; i < 4; i++) {
        if (p->snap)
            bs_tween_snap(tw[i], v[i]);
        else
            bs_tween_retarget(tw[i], v[i], now, BS_FOCUS_SLIDE_MS);
    }
    p->snap = false;
}

static void draw(void *state, const bs_screen_model *m, bs_paint_ctx *ctx)
{
    page_paint *p = state;
    bs_backdrop_draw(&p->backdrop, ctx->textures, ctx->now_ms);
    /* A soft shade behind the list, so rows read over bright fanart. */
    bs_gfx_rrect((bs_rect){0, LIST_TOP - 140, BS_CANVAS_W, BS_CANVAS_H - LIST_TOP + 140}, 0,
                 (bs_color){0.035f, 0.035f, 0.043f, 0}, (bs_color){0.035f, 0.035f, 0.043f, 0.85f});

    p->fade_end = -1;
    bs_info_layout layout = {
        .x = LEFT,
        .logo_bottom = LOGO_BOTTOM,
        .logo_max_w = LOGO_MAX_W,
        .logo_max_h = LOGO_MAX_H,
        .width = TEXT_W,
        .overview_lines = 0, /* the reference shows none: the list is the page */
    };
    bs_info_area_draw(&m->info, &layout, ctx, &p->fade_end);
    draw_episode_panel(ctx, &m->info);

    sections s = find(m);
    bool have_ring = false;
    bs_rect ring = {0};

    /* The main button. */
    if (s.buttons && s.buttons->item_count) {
        const bs_model_item *item = &s.buttons->items[0];
        const char *label = item->lines[0] ? item->lines[0] : "";
        float lw = bs_text_width(ctx->text, BS_FONT_MEDIUM, BTN_LABEL, label);
        float w = lw + 2 * BTN_PAD;
        if (w < BTN_MIN_W)
            w = BTN_MIN_W;
        bs_rect r = {LEFT, BTN_Y, w, BTN_H};
        bs_hit_item(m, s.buttons, 0, r);
        bs_color text = BS_COLOR_TEXT;
        if (item->primary && !item->disabled) {
            bs_gfx_rrect(r, BTN_RADIUS, bs_accent(), bs_accent()); /* flat, as every button */
            text = bs_accent_on();
        } else {
            bs_gfx_rrect(r, BTN_RADIUS, (bs_color){0.14f, 0.14f, 0.16f, 0.88f}, (bs_color){0.14f, 0.14f, 0.16f, 0.88f});
            if (item->disabled)
                text = BS_COLOR_TEXT_DIM;
        }
        bs_text_draw(ctx->text, BS_FONT_MEDIUM, BTN_LABEL, LEFT + (w - lw) / 2, BTN_Y + BTN_H / 2 + 13, label, text);
        /* The Unplayable reason for the Episode it plays, beside it (21). */
        bs_cant_play_line(ctx, m->info.unplayable, LEFT + w + 40, BTN_Y + BTN_H / 2 + 11, 30, RIGHT - LEFT - w - 40);
        if (s.focus_kind == BS_SECTION_BUTTONS && !item->disabled) {
            ring = r;
            have_ring = true;
        }
    }

    /* The Season tabs: a long run (20 Seasons) slides sideways to keep the
     * selected tab in view. Only MAX_TABS are laid out, from tab_lo, a
     * window kept around the selected one (US-19: a daily show's 80
     * Seasons). */
    int all_tabs = s.tabs ? (int)s.tabs->item_count : 0, selected = 0;
    for (int i = 0; i < all_tabs; i++)
        if (s.tabs->items[i].selected)
            selected = i;
    int lo = bs_tab_window(all_tabs, selected, MAX_TABS, TAB_MARGIN, p->tab_lo);
    if (lo != p->tab_lo) {
        /* The layout's origin moves to tab `lo`: shift the slide by the
         * tabs between, so nothing jumps. */
        float shift = 0;
        for (int i = lo < p->tab_lo ? lo : p->tab_lo; i < (lo < p->tab_lo ? p->tab_lo : lo) && i < all_tabs; i++)
            shift += bs_text_width(ctx->text, s.tabs->items[i].selected ? BS_FONT_SEMIBOLD : BS_FONT_MEDIUM, TAB_SIZE,
                                   s.tabs->items[i].lines[0] ? s.tabs->items[i].lines[0] : "") +
                     TAB_GAP;
        if (lo < p->tab_lo)
            shift = -shift;
        p->tab_scroll.from -= shift;
        p->tab_scroll.to -= shift;
    }
    p->tab_lo = lo;
    size_t tab_count = (size_t)(all_tabs - lo);
    if (tab_count > MAX_TABS)
        tab_count = MAX_TABS;
    const bs_model_item *tabs = s.tabs ? s.tabs->items + lo : NULL;
    float tx[MAX_TABS], tw[MAX_TABS];
    float x = TABS_LEFT, sel_l = TABS_LEFT, sel_r = TABS_LEFT;
    for (size_t i = 0; i < tab_count; i++) {
        const bs_model_item *tab = &tabs[i];
        tw[i] = bs_text_width(ctx->text, tab->selected ? BS_FONT_SEMIBOLD : BS_FONT_MEDIUM, TAB_SIZE,
                              tab->lines[0] ? tab->lines[0] : "");
        tx[i] = x;
        if (tab->selected) {
            sel_l = x;
            sel_r = x + tw[i];
        }
        x += tw[i] + TAB_GAP;
    }
    float want = (float)p->tab_scroll.to;
    if (sel_r - want > RIGHT - 60)
        want = sel_r - (RIGHT - 60);
    if (sel_l - want < TABS_LEFT)
        want = sel_l - TABS_LEFT;
    if (p->snap)
        bs_tween_snap(&p->tab_scroll, want);
    else
        bs_tween_retarget(&p->tab_scroll, want, ctx->now_ms, BS_FOCUS_SLIDE_MS);
    float tab_shift = (float)bs_tween_value(&p->tab_scroll, ctx->now_ms);
    bs_rect tabs_clip = {TABS_LEFT - 30, TABS_BASELINE - 60, RIGHT - TABS_LEFT + 30, 90};
    bs_gfx_clip(&tabs_clip);
    bs_hit_clip(&tabs_clip);
    for (size_t i = 0; i < tab_count; i++) {
        const bs_model_item *tab = &tabs[i];
        int index = lo + (int)i; /* in the section */
        float at = tx[i] - tab_shift;
        if (at >= TABS_LEFT - 30 && at + tw[i] <= RIGHT) /* inside the tabs' window */
            bs_hit_item(m, s.tabs, index, (bs_rect){at - TAB_PAD, TABS_BASELINE - 46, tw[i] + 2 * TAB_PAD, 66});
        bs_text_draw(ctx->text, tab->selected ? BS_FONT_SEMIBOLD : BS_FONT_MEDIUM, TAB_SIZE, at, TABS_BASELINE,
                     tab->lines[0] ? tab->lines[0] : "",
                     tab->selected ? BS_COLOR_TEXT : (bs_color){0.94f, 0.92f, 0.88f, 0.72f});
        if (tab->selected)
            bs_gfx_rrect((bs_rect){at - 10, TAB_BAR_Y, tw[i] + 20, 6}, 3, bs_accent(), bs_accent());
        if (s.focus_kind == BS_SECTION_TABS && index == s.focus_item) {
            ring = (bs_rect){tx[i] - want - TAB_PAD, TABS_BASELINE - 46, tw[i] + 2 * TAB_PAD, 66};
            have_ring = true;
        }
    }
    bs_gfx_clip(NULL);
    bs_hit_clip(NULL);
    bs_color divider = {0.94f, 0.92f, 0.88f, 0.12f};
    bs_gfx_rrect((bs_rect){ROW_LEFT, LIST_TOP, RIGHT - ROW_LEFT, 2}, 0, divider, divider);

    /* The Episode list, scrolled, clipped where its first row rests (less
     * the 1 the line between two rows starts above a row, so a scrolled
     * list keeps that line as its top edge), so the margin under the
     * divider stays clear while it scrolls (ticket 62). The ring is drawn
     * after, unclipped, where the row will settle. */
    float scroll = (float)bs_tween_value(&p->scroll, ctx->now_ms);
    float list_y = LIST_Y;
    bs_rect list_clip = bs_scroll_clip(list_y - 1, scroll, 0);
    bs_gfx_clip(&list_clip);
    bs_hit_clip(&list_clip);
    int count = s.list ? (int)s.list->item_count : 0;
    if (s.focus_kind == BS_SECTION_EPISODE_LIST && s.focus_item >= 0 && s.focus_item < count) {
        /* Where the focused row will be once the scroll settles, so the
         * ring and the list arrive together; before the loop, which skips
         * rows out of view (US-19: after a jump longer than the window the
         * ring would be absent, then slide in from its old place). */
        ring = (bs_rect){ROW_LEFT, list_y + (float)s.focus_item * ROW_H + 4 - (float)p->scroll.to, RIGHT - ROW_LEFT,
                         ROW_H - 8};
        have_ring = true;
    }
    for (int i = 0; i < count; i++) {
        float top = list_y + (float)i * ROW_H - scroll;
        if (top + ROW_H < LIST_TOP || top > BS_CANVAS_H)
            continue;
        draw_row(ctx, &s.list->items[i], top);
        if (top >= LIST_TOP - ROW_H / 2 && top + ROW_H / 2 <= BS_CANVAS_H) /* mostly in view */
            bs_hit_item(m, s.list, i, (bs_rect){ROW_LEFT, top, RIGHT - ROW_LEFT, ROW_H});
        if (i + 1 < count)
            bs_gfx_rrect((bs_rect){ROW_LEFT, top + ROW_H - 1, RIGHT - ROW_LEFT, 1.5f}, 0, divider, divider);
    }
    /* Rows running off the bottom fade into the background, across the
     * whole window (full bleed, gfx.h), so out of the list's clip. */
    bs_gfx_clip(NULL);
    bs_hit_clip(NULL);
    bs_gfx_rrect((bs_rect){0, BS_CANVAS_H - FADE_H, BS_CANVAS_W, FADE_H}, 0, (bs_color){0.035f, 0.035f, 0.043f, 0},
                 (bs_color){0.035f, 0.035f, 0.043f, 1});
    if (count == 0 && s.tabs && s.tabs->item_count == 0)
        bs_text_draw(ctx->text, BS_FONT_REGULAR, 34, LEFT, LIST_TOP + 70, "No Episodes yet", BS_COLOR_TEXT_DIM);

    p->has_ring = have_ring;
    if (have_ring) {
        ring_to(p, ring, ctx->now_ms);
        bs_rect r = {(float)bs_tween_value(&p->ring_x, ctx->now_ms), (float)bs_tween_value(&p->ring_y, ctx->now_ms),
                     (float)bs_tween_value(&p->ring_w, ctx->now_ms), (float)bs_tween_value(&p->ring_h, ctx->now_ms)};
        bs_gfx_clip(NULL);
        bs_hit_clip(NULL);
        bs_gfx_ring((bs_rect){r.x - RING_GAP, r.y - RING_GAP, r.w + 2 * RING_GAP, r.h + 2 * RING_GAP},
                    RING_RADIUS + RING_GAP, 4, 0, bs_accent());
    }
    bs_gfx_clip(NULL);
    bs_hit_clip(NULL);
}

const bs_painter bs_painter_series_page = {
    .name = "series_page",
    .create = create,
    .destroy = destroy,
    .update = update,
    .draw = draw,
    .animations_end = animations_end,
};
