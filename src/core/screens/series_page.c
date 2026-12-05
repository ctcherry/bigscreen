/*
 * The Series page (visual reference A-series-detail), opened by Select on a
 * Series poster (or Go to Series) with bs_series_page_params. Top to
 * bottom, in three sections:
 *
 *   BUTTONS       the main button, naming the Episode it plays: the Next Up
 *                 Episode (library.h, bs_next_up_index), "Play S2·E5",
 *                 primary. When everything is Watched it offers the first
 *                 playable Episode again. When the Next Up Episode has no
 *                 file it is disabled: "S2·E5 missing" (aired), or
 *                 "S2·E6 · Airs 14 Nov" (not aired yet), and focus starts on
 *                 the first playable Episode after it (else the nearest one
 *                 before it).
 *   TABS          one tab per Season that has Episodes, Season 1 up, with
 *                 Specials (Season 0) last and only when a special has a
 *                 file. The `selected` tab is the Season listed below.
 *   EPISODE_LIST  the selected Season's Episodes, one row per file (a
 *                 multi-episode file is one row, "S1·E1–E2") or per Episode
 *                 without one. Lines: [0] "S1·E1" or "S1·E1–E2", [1] the
 *                 title(s), [2] the air date ("Jan 10, 2025"), or "Missing" /
 *                 "Airs 14 Nov" on a dimmed (disabled) row; plus
 *                 runtime_min, the Watched tick (every Episode of the row)
 *                 and the Resume Point bar.
 *
 * Focus starts on the main button (or as above, or on the Episode the
 * params name). Down/Up move between the three sections; Left/Right on the
 * tabs switch Season at once. Select on the main button or on a playable
 * row calls bs_core_play for that Episode (ticket 09 plays it); nothing on
 * a dimmed row. The information area carries the Series' art, details,
 * Season count and a "Following" / "Ignored" tag when the Follow State
 * isn't Automatic.
 *
 * Media Facts (core/media_facts.h): each row with a measured file has its
 * short line (bs_model_item.media), and the information area's `episode`
 * panel describes the Episode focus is on: the focused row's, or the main
 * button's while focus is on it; none on the tabs. Its badges and details
 * line are that Episode's file's. Overviews and facts are loaded with the
 * Episodes (bs_library_series_episode_extras), not per build.
 *
 * If the Series leaves the Library while the page is open, the page keeps
 * what it showed with a disabled "No longer in the Library" in place of the
 * main button (wayfinder 18). Back is the core's: pop one level.
 */
#include "core/screens/series_page.h"
#include "core/screens/title_model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/timefmt.h"
#include "core/util.h"

/* One Episode row: Episodes first .. first + n - 1 (consecutive, same
 * Season, the same file when n > 1). */
typedef struct row {
    size_t first, n;
} row;

typedef struct season_tab {
    int season;
    row *rows;
    size_t count;
} season_tab;

typedef enum area { AREA_BUTTON, AREA_TABS, AREA_LIST } area;

typedef struct page_state {
    char *key;
    bool gone; /* no longer in the Library */
    bs_library_series series;
    bs_library_series_details details;
    bs_library_episodes eps;
    bs_library_episode_extra *extras; /* one per Episode of eps (Media Facts); NULL = none known */
    season_tab *tabs;
    size_t tab_count;
    int target;           /* the Episode the main button names; -1 = none */
    area area;
    size_t tab;           /* the selected tab */
    size_t row;           /* the focused row in it */
    int64_t now_ms;       /* the wall time the statuses were worked out at */
    int64_t next_change_ms; /* wall time: the next status change with only time passing; -1 = none (KS01) */
    /* Ticket 14: Play was pressed here and playback hasn't come back yet;
     * the main button's Episode when it was. */
    bool playing;
    char *played_target;
    /* Ticket 45: the user moved the season selector during this visit;
     * until they play something, refreshes keep their Season. */
    bool hand_picked;
} page_state;

/* ---- Building the rows ------------------------------------------------------ */

static void free_tabs(page_state *p)
{
    for (size_t i = 0; i < p->tab_count; i++)
        free(p->tabs[i].rows);
    free(p->tabs);
    p->tabs = NULL;
    p->tab_count = 0;
}

static void add_season(page_state *p, int season)
{
    season_tab tab = {.season = season};
    bool has_file = false;
    size_t cap = 0;
    for (size_t i = 0; i < p->eps.count; i++) {
        const bs_library_episode *e = &p->eps.items[i];
        if (e->season != season)
            continue;
        has_file |= e->file_id != 0;
        row *last = tab.count ? &tab.rows[tab.count - 1] : NULL;
        if (last && e->file_id && p->eps.items[last->first].file_id == e->file_id && last->first + last->n == i) {
            last->n++; /* the next Episode on the same file */
            continue;
        }
        if (tab.count == cap) {
            cap = cap ? cap * 2 : 16;
            tab.rows = bs_xrealloc(tab.rows, cap * sizeof *tab.rows);
        }
        tab.rows[tab.count++] = (row){.first = i, .n = 1};
    }
    /* Specials only matter when one has a file: Sonarr lists every special
     * TVDB knows of, nearly all of them never downloaded. */
    if (!tab.count || (season == 0 && !has_file)) {
        free(tab.rows);
        return;
    }
    p->tabs = bs_xrealloc(p->tabs, (p->tab_count + 1) * sizeof *p->tabs);
    p->tabs[p->tab_count++] = tab;
}

static void build_tabs(page_state *p)
{
    free_tabs(p);
    int prev = 0;
    for (size_t i = 0; i < p->eps.count; i++) {
        int season = p->eps.items[i].season;
        if (season > prev) {
            add_season(p, season);
            prev = season;
        }
    }
    add_season(p, 0); /* Specials last */
}

/* Where Episode `ep` is listed; false if its Season has no tab. */
static bool locate(const page_state *p, size_t ep, size_t *tab, size_t *row_index)
{
    for (size_t t = 0; t < p->tab_count; t++)
        for (size_t r = 0; r < p->tabs[t].count; r++) {
            const row *rw = &p->tabs[t].rows[r];
            if (ep >= rw->first && ep < rw->first + rw->n) {
                *tab = t;
                *row_index = r;
                return true;
            }
        }
    return false;
}

static int find_episode(const page_state *p, const char *key)
{
    for (size_t i = 0; key && i < p->eps.count; i++)
        if (strcmp(p->eps.items[i].key, key) == 0)
            return (int)i;
    return -1;
}

static bool playable(const page_state *p, size_t ep) { return p->eps.items[ep].status == BS_EPISODE_PLAYABLE; }

/* The main button's Episode: Next Up, or once everything is Watched the
 * first playable regular Episode again; -1 for none. */
static int main_target(const page_state *p)
{
    int next = bs_next_up_index(p->eps.items, p->eps.count);
    if (next >= 0)
        return next;
    for (size_t i = 0; i < p->eps.count; i++)
        if (p->eps.items[i].season > 0 && playable(p, i))
            return (int)i;
    return -1;
}

/* Where focus goes when the main button can't play: the first playable
 * regular Episode after the target, else the nearest playable one before
 * it, else any playable Episode. -1 if there is none. */
static int first_playable_after(const page_state *p, int target)
{
    for (size_t i = (size_t)target + 1; i < p->eps.count; i++)
        if (p->eps.items[i].season > 0 && playable(p, i))
            return (int)i;
    for (int i = target - 1; i >= 0; i--)
        if (p->eps.items[i].season > 0 && playable(p, (size_t)i))
            return i;
    for (size_t i = 0; i < p->eps.count; i++)
        if (playable(p, i))
            return (int)i;
    return -1;
}

static bool button_enabled(const page_state *p) { return !p->gone && p->target >= 0 && playable(p, (size_t)p->target); }

/* Focus on Episode `ep`'s row, or on the first tab. */
static void focus_episode(page_state *p, int ep)
{
    if (ep >= 0 && locate(p, (size_t)ep, &p->tab, &p->row)) {
        p->area = AREA_LIST;
        return;
    }
    p->tab = 0;
    p->row = 0;
    p->area = p->tab_count ? AREA_TABS : AREA_BUTTON;
}

/* The row focus lands on in a newly selected tab: the main button's
 * Episode if it is listed there, else the first row. */
static size_t anchor_row(const page_state *p, size_t tab)
{
    size_t t, r;
    if (p->target >= 0 && locate(p, (size_t)p->target, &t, &r) && t == tab)
        return r;
    return 0;
}

/* Select the main button's Season (ticket 45), its Episode's row anchored.
 * Focus on a row of another Season moves up to the tabs. */
static void follow_target(page_state *p)
{
    size_t t, r;
    if (p->target < 0 || !locate(p, (size_t)p->target, &t, &r) || t == p->tab)
        return;
    p->tab = t;
    p->row = r;
    if (p->area == AREA_LIST)
        p->area = AREA_TABS;
}

/* ---- Loading ------------------------------------------------------------------- */

static bool load(bs_core *core, page_state *p)
{
    sqlite3 *db = bs_core_library_db(core);
    bs_library_series series;
    bs_library_series_details details;
    if (!bs_library_series_get(db, p->key, &series, &details)) {
        p->gone = true; /* keep showing what was last known */
        p->next_change_ms = -1; /* and don't wake for it again */
        return false;
    }
    bs_library_series_free(&p->series);
    bs_library_series_details_clear(&p->details);
    p->series = series;
    p->details = details;
    p->gone = false;
    p->now_ms = bs_core_wall_ms(core);
    bs_library_episode_extras_free(p->extras, p->eps.count);
    bs_library_episodes_clear(&p->eps);
    bs_library_series_episodes(db, p->key, p->now_ms, &p->eps);
    bs_library_series_episode_extras(db, p->key, &p->eps, &p->extras);
    p->next_change_ms = bs_library_episodes_next_status_change(&p->eps, p->now_ms);
    build_tabs(p);
    p->target = main_target(p);
    return true;
}

/* Focus where a page opening puts it. */
static void initial_focus(page_state *p, const char *episode_key)
{
    int ep = find_episode(p, episode_key);
    if (ep >= 0) {
        focus_episode(p, ep);
        return;
    }
    if (button_enabled(p)) {
        p->area = AREA_BUTTON;
        size_t t, r;
        p->tab = locate(p, (size_t)p->target, &t, &r) ? t : 0;
        p->row = anchor_row(p, p->tab);
        return;
    }
    focus_episode(p, first_playable_after(p, p->target >= 0 ? p->target : -1));
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    const bs_series_page_params *in = params;
    page_state *p = bs_xcalloc(1, sizeof *p);
    p->key = bs_xstrdup(in->series_key);
    p->details.rating = -1;
    p->target = -1;
    p->next_change_ms = -1;
    load(core, p);
    initial_focus(p, in->episode_key);
    screen->state = p;
}

static void leave(bs_core *core, bs_screen *screen)
{
    page_state *p = screen->state;
    free(p->key);
    free(p->played_target);
    bs_library_series_free(&p->series);
    bs_library_series_details_clear(&p->details);
    bs_library_episode_extras_free(p->extras, p->eps.count);
    bs_library_episodes_clear(&p->eps);
    free_tabs(p);
    free(p);
    screen->state = NULL;
}

/* A mark or a sync: the same Season and the same row (by its first
 * Episode) stay focused when they still exist. */
static void on_data_changed(bs_core *core, bs_screen *screen)
{
    page_state *p = screen->state;
    int season = p->tab < p->tab_count ? p->tabs[p->tab].season : -1;
    size_t old_row = p->row;
    char *focused = NULL;
    if (p->tab < p->tab_count && p->row < p->tabs[p->tab].count)
        focused = bs_xstrdup(p->eps.items[p->tabs[p->tab].rows[p->row].first].key);
    if (!load(core, p)) {
        free(focused);
        if (p->area == AREA_BUTTON)
            p->area = p->tab_count ? AREA_TABS : AREA_BUTTON;
        return;
    }
    int ep = find_episode(p, focused);
    free(focused);
    size_t t, r;
    if (ep >= 0 && locate(p, (size_t)ep, &t, &r)) {
        p->tab = t;
        p->row = r;
    } else {
        /* The focused row is gone: the nearest neighbour, which in the
         * same Season is the row now at its place (clamped below); in
         * another it is the first (CS-12). */
        p->tab = 0;
        bool same_season = false;
        for (size_t i = 0; i < p->tab_count; i++)
            if (p->tabs[i].season == season) {
                p->tab = i;
                same_season = true;
            }
        p->row = same_season ? old_row : 0;
    }
    if (p->tab >= p->tab_count)
        p->tab = p->row = 0;
    else if (p->row >= p->tabs[p->tab].count)
        p->row = p->tabs[p->tab].count ? p->tabs[p->tab].count - 1 : 0;
    if (p->area == AREA_BUTTON && !button_enabled(p))
        p->area = p->tab_count ? AREA_TABS : AREA_BUTTON;
    /* Back from playback (ticket 14, story 69): focus stays on the item
     * played from, unless the main button moved on to a next Episode.
     * Ticket 45: the selected Season follows the main button's Episode
     * ("End of Season 2", Back: Season 3 for S3·E1), except while focus
     * stays on the row played from. */
    if (p->playing && bs_core_top_kind(core) == BS_SCREEN_series_page) {
        const char *now_target = p->target >= 0 ? p->eps.items[p->target].key : NULL;
        bool moved = now_target && (!p->played_target || strcmp(now_target, p->played_target) != 0);
        if (moved && button_enabled(p))
            p->area = AREA_BUTTON;
        if (moved || p->area != AREA_LIST)
            follow_target(p);
        p->playing = false;
        return;
    }
    /* Any other refresh (a mark, a sync): the same, unless the user picked
     * a Season by hand during this visit or focus is on a row. */
    if (!p->hand_picked && p->area != AREA_LIST)
        follow_target(p);
}

/* ---- Actions --------------------------------------------------------------------- */

static void play(bs_core *core, page_state *p, size_t ep)
{
    free(p->played_target);
    p->played_target = p->target >= 0 ? bs_xstrdup(p->eps.items[p->target].key) : NULL;
    p->playing = true;
    p->hand_picked = false; /* the Season follows Play again afterwards */
    bs_subject subject = {.kind = BS_SUBJECT_EPISODE, .key = p->eps.items[ep].key};
    bs_core_play(core, &subject, false);
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    page_state *p = screen->state;
    p->playing = false; /* any input here: playback is over */
    const season_tab *tab = p->tab < p->tab_count ? &p->tabs[p->tab] : NULL;
    bs_action a = event->action;
    /* page_up / page_down (pad LB/RB, ticket 23): the previous or next
     * Season, wherever focus is on the page. */
    if (a == BS_ACTION_PAGE_UP || a == BS_ACTION_PAGE_DOWN) {
        size_t next = a == BS_ACTION_PAGE_UP ? (p->tab > 0 ? p->tab - 1 : p->tab)
                                             : (p->tab + 1 < p->tab_count ? p->tab + 1 : p->tab);
        if (next == p->tab)
            return false;
        p->tab = next;
        p->row = anchor_row(p, p->tab);
        p->hand_picked = true;
        if (p->area == AREA_LIST && !p->tabs[p->tab].count)
            p->area = AREA_TABS;
        return true;
    }
    switch (p->area) {
    case AREA_BUTTON:
        if (a == BS_ACTION_DOWN && tab) {
            p->area = AREA_TABS;
            return true;
        }
        if (a == BS_ACTION_SELECT && button_enabled(p)) {
            play(core, p, (size_t)p->target);
            return true;
        }
        return a == BS_ACTION_SELECT;
    case AREA_TABS:
        if (a == BS_ACTION_LEFT && p->tab > 0) {
            p->tab--;
            p->row = anchor_row(p, p->tab);
            p->hand_picked = true;
            return true;
        }
        if (a == BS_ACTION_RIGHT && p->tab + 1 < p->tab_count) {
            p->tab++;
            p->row = anchor_row(p, p->tab);
            p->hand_picked = true;
            return true;
        }
        if (a == BS_ACTION_UP && button_enabled(p)) {
            p->area = AREA_BUTTON;
            return true;
        }
        if ((a == BS_ACTION_DOWN || a == BS_ACTION_SELECT) && tab && tab->count) {
            p->area = AREA_LIST;
            return true;
        }
        return false;
    case AREA_LIST:
        if (!tab)
            return false;
        if (a == BS_ACTION_UP) {
            if (p->row > 0)
                p->row--;
            else
                p->area = AREA_TABS;
            return true;
        }
        if (a == BS_ACTION_DOWN && p->row + 1 < tab->count) {
            p->row++;
            return true;
        }
        /* first / last: the ends of the Season's Episode list (CS-4). */
        int end = bs_action_list_end(a, (int)tab->count);
        if (end >= 0) {
            if (p->row == (size_t)end)
                return false;
            p->row = (size_t)end;
            return true;
        }
        if (a == BS_ACTION_SELECT && p->row < tab->count) {
            size_t ep = tab->rows[p->row].first;
            if (!p->gone && playable(p, ep))
                play(core, p, ep);
            return true; /* a dimmed row takes Select and does nothing */
        }
        return false;
    }
    return false;
}

/* ---- Screen Model ------------------------------------------------------------------ */

/* "S1·E1", or "S1·E1–E2" for a row covering several Episodes. */
static char *row_code(const page_state *p, const row *rw)
{
    const bs_library_episode *a = &p->eps.items[rw->first];
    const bs_library_episode *b = &p->eps.items[rw->first + rw->n - 1];
    if (rw->n > 1)
        return bs_xasprintf("S%d·E%d–E%d", a->season, a->number, b->number);
    return bs_xasprintf("S%d·E%d", a->season, a->number);
}

/* "Missing", "Airs 14 Nov", "Not aired yet", or NULL when playable. */
static char *status_text(const page_state *p, const bs_library_episode *e)
{
    if (e->status == BS_EPISODE_MISSING)
        return bs_xstrdup("Missing");
    if (e->status != BS_EPISODE_UNAIRED)
        return NULL;
    char day[32];
    if (bs_format_day_month(e->air_date, p->now_ms, day, sizeof day))
        return bs_xasprintf("Airs %s", day);
    return bs_xstrdup("Not aired yet");
}

static void add_main_button(const page_state *p, bs_screen_model *model, int section)
{
    if (p->gone) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "No longer in the Library");
        item->disabled = true;
        return;
    }
    if (p->target < 0)
        return;
    const bs_library_episode *e = &p->eps.items[p->target];
    bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_EPISODE, e->key);
    if (e->status == BS_EPISODE_PLAYABLE) {
        size_t t, r;
        char *code = locate(p, (size_t)p->target, &t, &r) ? row_code(p, &p->tabs[t].rows[r])
                                                           : bs_xasprintf("S%d·E%d", e->season, e->number);
        bs_model_item_set_line(item, 0, "Play %s", code);
        free(code);
        item->primary = true;
        item->progress = bs_watch_progress(&e->watch, e->runtime_min);
        return;
    }
    char *status = status_text(p, e);
    if (e->status == BS_EPISODE_MISSING)
        bs_model_item_set_line(item, 0, "S%d·E%d missing", e->season, e->number);
    else
        bs_model_item_set_line(item, 0, "S%d·E%d · %s", e->season, e->number, status);
    free(status);
    item->disabled = true;
}

static void add_row(const bs_core *core, const page_state *p, const row *rw, bs_screen_model *model, int section)
{
    const bs_library_episode *e = &p->eps.items[rw->first];
    bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_EPISODE, e->key);
    char *code = row_code(p, rw);
    bs_model_item_set_line(item, 0, "%s", code);
    free(code);
    /* The titles of every Episode on the file, when they differ. */
    char *title = bs_xstrdup(e->title ? e->title : "");
    bool watched = true;
    int runtime = 0;
    for (size_t i = rw->first; i < rw->first + rw->n; i++) {
        const bs_library_episode *x = &p->eps.items[i];
        watched &= x->watch.watched;
        runtime += x->runtime_min;
        if (i > rw->first && x->title && (!e->title || strcmp(x->title, e->title) != 0)) {
            char *joined = bs_xasprintf("%s%s%s", title, *title ? " / " : "", x->title);
            free(title);
            title = joined;
        }
    }
    if (*title)
        bs_model_item_set_line(item, 1, "%s", title);
    free(title);
    char *status = status_text(p, e);
    char date[32];
    if (status)
        bs_model_item_set_line(item, 2, "%s", status);
    else if (bs_format_air_date(e->air_date, date, sizeof date))
        bs_model_item_set_line(item, 2, "%s", date);
    free(status);
    item->disabled = p->gone || e->status != BS_EPISODE_PLAYABLE; /* a Series that left the Library plays nothing (CS-12) */
    item->watched = watched;
    item->progress = watched ? 0 : bs_watch_progress(&e->watch, e->runtime_min);
    item->runtime_min = runtime;
    /* Media Facts: the row's file at a glance. */
    if (p->extras && e->file_id) {
        char media[96];
        bs_media_short(&p->extras[rw->first].media, media, sizeof media);
        if (media[0])
            item->media = bs_xstrdup(media);
    }
    /* The can't-play mark (ticket 21): the file is the row's. */
    item->unplayable = e->status == BS_EPISODE_PLAYABLE &&
                       bs_library_unplayable(bs_core_library_db(core), BS_SUBJECT_EPISODE, e->key, NULL);
}

/* Media Facts: the Episode panel, for the row at Episode `first` (the
 * focused row, or the main button's). A multi-episode row is one file: its
 * facts, its first Episode's overview. */
static void set_episode_panel(const page_state *p, size_t first, bs_model_info *info)
{
    const bs_library_episode *e = &p->eps.items[first];
    size_t t, r;
    const row *rw = locate(p, first, &t, &r) ? &p->tabs[t].rows[r] : NULL;
    char *code = rw ? row_code(p, rw) : bs_xasprintf("S%d·E%d", e->season, e->number);
    info->episode.present = true;
    info->episode.heading = e->title ? bs_xasprintf("%s · %s", code, e->title) : bs_xstrdup(code);
    free(code);
    char meta[96] = "";
    char *status = status_text(p, e);
    if (status)
        snprintf(meta, sizeof meta, "%s", status);
    else
        bs_format_air_date(e->air_date, meta, sizeof meta);
    free(status);
    int runtime = 0;
    for (size_t i = first; i < first + (rw ? rw->n : 1); i++)
        runtime += p->eps.items[i].runtime_min;
    if (runtime > 0 && e->status == BS_EPISODE_PLAYABLE) {
        size_t len = strlen(meta);
        snprintf(meta + len, sizeof meta - len, "%s%d min", len ? " · " : "", runtime);
    }
    bs_model_info_set_text(&info->episode.meta, meta[0] ? meta : NULL);
    if (p->extras) {
        bs_model_info_set_text(&info->episode.overview, p->extras[first].overview);
        if (e->file_id)
            bs_title_info_set_media(info, &p->extras[first].media);
    }
}

static void build_stack_entry(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const page_state *p = screen->state;
    bs_model_push_screen(model, BS_SCREEN_series_page, BS_SUBJECT_SERIES, p->key);
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const page_state *p = screen->state;
    const bs_library_series *s = &p->series;
    bs_title_facts facts = bs_title_facts_of_series(s, &p->details);
    facts.key = p->key;
    bs_model_info *info = bs_title_info(model, &facts);

    /* The reason line above the buttons, for the Episode Play plays (21). */
    if (!p->gone && p->target >= 0 && p->eps.items[p->target].status == BS_EPISODE_PLAYABLE)
        bs_library_unplayable(bs_core_library_db(core), BS_SUBJECT_EPISODE, p->eps.items[p->target].key,
                              &info->unplayable);
    int buttons = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    add_main_button(p, model, buttons);
    int tabs = bs_model_add_section(model, BS_SECTION_TABS, NULL, 0);
    for (size_t t = 0; t < p->tab_count; t++) {
        char *season_key = bs_xasprintf("%s:season:%d", p->key, p->tabs[t].season);
        bs_model_item *item = bs_model_add_item(model, tabs, BS_CARD_TEXT, BS_SUBJECT_SEASON, season_key);
        free(season_key);
        if (p->tabs[t].season == 0)
            bs_model_item_set_line(item, 0, "Specials");
        else
            bs_model_item_set_line(item, 0, "Season %d", p->tabs[t].season);
        item->selected = t == p->tab;
    }
    int list = bs_model_add_section(model, BS_SECTION_EPISODE_LIST, NULL, 0);
    if (p->tab < p->tab_count)
        for (size_t r = 0; r < p->tabs[p->tab].count; r++)
            add_row(core, p, &p->tabs[p->tab].rows[r], model, list);

    /* The Episode panel follows focus: the main button's Episode, or the
     * focused row's; none on the tabs. */
    if (!p->gone && p->area == AREA_BUTTON && p->target >= 0)
        set_episode_panel(p, (size_t)p->target, info);
    else if (p->area == AREA_LIST && p->tab < p->tab_count && p->row < p->tabs[p->tab].count)
        set_episode_panel(p, p->tabs[p->tab].rows[p->row].first, info);

    switch (p->area) {
    case AREA_BUTTON:
        model->focus = button_enabled(p) ? (bs_focus){buttons, 0} : (bs_focus){-1, -1};
        break;
    case AREA_TABS:
        model->focus = p->tab_count ? (bs_focus){tabs, (int)p->tab} : (bs_focus){-1, -1};
        break;
    case AREA_LIST:
        model->focus = p->tab < p->tab_count && p->row < p->tabs[p->tab].count ? (bs_focus){list, (int)p->row}
                                                                               : (bs_focus){-1, -1};
        break;
    }
}

bool bs_series_page_is_for(const bs_screen *screen, const char *series_key)
{
    if (!screen || screen->kind != BS_SCREEN_series_page || !screen->state || !series_key)
        return false;
    const page_state *p = screen->state;
    return strcmp(p->key, series_key) == 0;
}

/* The mouse (ticket 23): the main button, a Season tab or an Episode row
 * (the three sections, by kind). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    page_state *p = screen->state;
    switch (kind) {
    case BS_SECTION_BUTTONS:
        if (!button_enabled(p))
            return false;
        p->area = AREA_BUTTON;
        return true;
    case BS_SECTION_TABS:
        if ((size_t)item >= p->tab_count)
            return false;
        if (p->tab != (size_t)item) {
            p->tab = (size_t)item;
            p->row = anchor_row(p, p->tab);
            p->hand_picked = true;
        }
        p->area = AREA_TABS;
        return true;
    case BS_SECTION_EPISODE_LIST:
        if (p->tab >= p->tab_count || (size_t)item >= p->tabs[p->tab].count)
            return false;
        p->area = AREA_LIST;
        p->row = (size_t)item;
        return true;
    default:
        return false;
    }
}

/* Codex KS01: an Unaired Episode turns Missing at its air time. */
static int64_t next_change_ms(const bs_screen *screen) { return ((const page_state *)screen->state)->next_change_ms; }

const bs_screen_ops bs_screen_series_page = {
    .name = "series_page",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .reloads_on = BS_CHANGE_WATCH | BS_CHANGE_TITLES | BS_CHANGE_CLOCK,
    .build_stack_entry = build_stack_entry,
    .build_model = build_model,
    .on_focus = on_focus,
    .next_change_ms = next_change_ms,
};
