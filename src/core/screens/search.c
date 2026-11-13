/*
 * Search: find a Movie or Series by any of its names (core/search_index.h).
 *
 * The screen has a KEYBOARD (A-Z then 0-9 in six columns, then Space,
 * Delete and Clear, each two columns wide) on the left and the results, one
 * mixed poster grid labelled "Movie" / "Series", on the right. Focus starts
 * on "A". Right from the keyboard's last column enters the results and Left
 * from their first column returns to the keyboard, to the key it left. The
 * focused result drives the information area and backdrop, so the top hit
 * shows while the Household is still typing on the keyboard. OK on a result
 * opens the Title's page.
 *
 * Model sections, in order: ROW "Search" (one text item: the query), the
 * KEYBOARD, and the results GRID (its empty text is the hint, or "No ...
 * match"). Typed text comes from a physical keyboard (bs_core_on_text; "\b"
 * deletes a character: the keyboard's Backspace, at the OS repeat, and the
 * pad's X). Back (Escape, a remote's Back, the pad's B) is always the usual
 * Back, and Backspace in an empty field does nothing (Windows ticket 54).
 *
 * The field like a text field (Windows ticket 54): opening Search with "/"
 * or from the rail (on_opened) shows the query selected; the first typed
 * character replaces it, "\b" clears it, anything else keeps it. The
 * keyboard's Enter (a select with `from_enter`) goes to the first result,
 * or does nothing with none; it presses the focused on-screen key only
 * while the on-screen keyboard is being driven: since the last typed
 * character an arrow moved its focus, or a key was pressed. So Enter after
 * typing goes to the results, and a remote whose OK arrives as KEY_ENTER
 * (named "Return" like the keyboard's) still types the key it moved to.
 * A remote's OK (Select, KEY_OK), the pad's A and a click always press it.
 * Up from the results' top row goes back to the keyboard.
 *
 * The query, results and focus live in this screen's state, which the
 * section switch keeps while bigscreen runs. The index is the core's
 * (bs_core_search_index), rebuilt at idle after the catalog changes; this
 * screen holds a reference to the one its hits came from and moves to a new
 * one when the core has swapped it in, re-running the query.
 *
 * The results grid moves focus with the grids' bs_poster_grid_move, at its
 * own four columns (the posters sit beside the keyboard).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/screens/poster_grid.h"
#include "core/screens/screen.h"
#include "core/screens/series_page.h"
#include "core/search_index.h"
#include "core/util.h"

#define KEY_COLUMNS 6
#define KEY_COUNT 39 /* 26 letters, 10 digits, Space, Delete, Clear */
#define KEY_SPACE 36
#define KEY_DELETE 37
#define KEY_CLEAR 38
#define RESULT_COLUMNS 4
#define MAX_QUERY_BYTES 80

typedef enum area { AREA_KEYBOARD, AREA_RESULTS } area;

typedef struct search_state {
    bs_search_index *index; /* a retained reference; NULL until first needed */
    char query[MAX_QUERY_BYTES + 1];
    size_t query_len;
    bs_search_hits hits;
    area area;
    int key;    /* focused key */
    int result; /* focused result; kept while the focus is on the keyboard */
    bool selected;  /* the query shows selected: typing replaces it */
    bool on_screen; /* the on-screen keyboard is driven: Enter presses its key */
} search_state;

/* ---- Keys and results ----------------------------------------------------------- */

static void key_label(int key, char out[8])
{
    if (key < 26)
        snprintf(out, 8, "%c", 'A' + key);
    else if (key < 36)
        snprintf(out, 8, "%c", '0' + (key - 26));
    else
        snprintf(out, 8, "%s", key == KEY_SPACE ? "Space" : key == KEY_DELETE ? "Delete" : "Clear");
}

#define ENTER_RESULTS (-2)

/* Where focus goes from `key`: a key, -1 for an edge, or ENTER_RESULTS. */
static int key_move(int key, bs_action action)
{
    if (key >= KEY_SPACE) { /* the wide row */
        switch (action) {
        case BS_ACTION_LEFT:
            return key > KEY_SPACE ? key - 1 : -1;
        case BS_ACTION_RIGHT:
            return key < KEY_CLEAR ? key + 1 : ENTER_RESULTS;
        case BS_ACTION_UP:
            return 30 + (key - KEY_SPACE) * 2; /* 30, 32, 34: the key above its left half */
        default:
            return -1;
        }
    }
    int col = key % KEY_COLUMNS, row = key / KEY_COLUMNS;
    switch (action) {
    case BS_ACTION_LEFT:
        return col > 0 ? key - 1 : -1;
    case BS_ACTION_RIGHT:
        return col < KEY_COLUMNS - 1 ? key + 1 : ENTER_RESULTS;
    case BS_ACTION_UP:
        return row > 0 ? key - KEY_COLUMNS : -1;
    case BS_ACTION_DOWN:
        return row < 5 ? key + KEY_COLUMNS : KEY_SPACE + col / 2;
    default:
        return -1;
    }
}

/* ---- The query ------------------------------------------------------------------ */

static bool query_is_blank(const search_state *s)
{
    for (size_t i = 0; i < s->query_len; i++)
        if (s->query[i] != ' ')
            return false;
    return true;
}

/* Runs the query. Focus stays on the same Title when it is still a hit,
 * else the first; with no hits it is on the keyboard. */
static void run_query(search_state *s, const char *keep_key)
{
    char *keep = keep_key ? bs_xstrdup(keep_key) : NULL;
    bs_search_hits_clear(&s->hits);
    if (s->index)
        bs_search_index_query(s->index, s->query, &s->hits);
    s->result = 0;
    for (size_t i = 0; keep && i < s->hits.count; i++)
        if (strcmp(s->hits.items[i].key, keep) == 0)
            s->result = (int)i;
    free(keep);
    if (s->hits.count == 0)
        s->area = AREA_KEYBOARD;
}

/* Moves to the core's index when it has changed, re-running the query. The
 * selected result stays on the same Title when it is still a hit. */
static void use_index(search_state *s, bs_search_index *index)
{
    if (!index || index == s->index)
        return;
    /* The old index is still alive: this screen holds a reference to it. */
    char *keep = s->result < (int)s->hits.count ? bs_xstrdup(s->hits.items[s->result].key) : NULL;
    bs_search_hits_clear(&s->hits);
    bs_search_index_free(s->index);
    s->index = bs_search_index_retain(index);
    run_query(s, keep);
    free(keep);
}

static void query_changed(search_state *s)
{
    run_query(s, NULL);
}

static void append_text(search_state *s, const char *utf8)
{
    size_t n = strlen(utf8);
    if (s->query_len + n > MAX_QUERY_BYTES)
        return;
    memcpy(s->query + s->query_len, utf8, n + 1);
    s->query_len += n;
    query_changed(s);
}

static void delete_char(search_state *s)
{
    if (!s->query_len)
        return;
    do
        s->query_len--;
    while (s->query_len && ((unsigned char)s->query[s->query_len] & 0xC0) == 0x80);
    s->query[s->query_len] = '\0';
    query_changed(s);
}

static void clear_query(search_state *s)
{
    s->query[0] = '\0';
    s->query_len = 0;
    query_changed(s);
}

/* ---- Screen ops ---------------------------------------------------------------- */

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    search_state *s = bs_xcalloc(1, sizeof *s);
    screen->state = s; /* focus starts on "A" (key 0) */
}

static void leave(bs_core *core, bs_screen *screen)
{
    search_state *s = screen->state;
    bs_search_hits_clear(&s->hits);
    bs_search_index_free(s->index);
    free(s);
    screen->state = NULL;
}

static bool on_text(bs_core *core, bs_screen *screen, const char *utf8)
{
    search_state *s = screen->state;
    use_index(s, bs_core_search_index(core));
    bool typed = false;
    /* One code point at a time, so a composed string types as it arrives.
     * Control characters and "/" (the Search Action) never type. */
    for (const char *p = utf8; *p;) {
        size_t n = 1;
        while (((unsigned char)p[n] & 0xC0) == 0x80)
            n++;
        if (*p == '\b') { /* Backspace, pad X (ticket 23): one character off, or the selection */
            typed = typed || s->query_len > 0 || s->selected;
            if (s->selected)
                clear_query(s);
            else
                delete_char(s);
            s->selected = false;
            s->on_screen = false;
        } else if ((unsigned char)*p >= 0x20 && *p != 0x7F && *p != '/') {
            char one[8] = {0};
            memcpy(one, p, n < 7 ? n : 7);
            if (s->selected) { /* typing over the selection */
                s->query[0] = '\0';
                s->query_len = 0;
                s->selected = false;
            }
            append_text(s, one);
            typed = true;
            s->on_screen = false;
        }
        p += n;
    }
    return typed;
}

static void press_key(search_state *s, int key)
{
    if (key == KEY_DELETE) {
        delete_char(s);
    } else if (key == KEY_CLEAR) {
        clear_query(s);
    } else if (key == KEY_SPACE) {
        if (s->query_len && s->query[s->query_len - 1] != ' ')
            append_text(s, " ");
    } else {
        char label[8];
        key_label(key, label);
        for (char *c = label; *c; c++)
            if (*c >= 'A' && *c <= 'Z')
                *c = (char)(*c - 'A' + 'a');
        append_text(s, label);
    }
}

/* Whether the hit's Title is still in the Library, by its page's getter. */
static bool still_in_library(const bs_core *core, const bs_search_hit *hit)
{
    sqlite3 *db = bs_core_library_db(core);
    bool found;
    if (hit->is_series) {
        bs_library_series series;
        bs_library_series_details d;
        found = bs_library_series_get(db, hit->key, &series, &d);
        bs_library_series_free(&series);
        bs_library_series_details_clear(&d);
    } else {
        bs_library_movie movie;
        bs_library_movie_details d;
        found = bs_library_movie_get(db, hit->key, &movie, &d);
        bs_library_movie_free(&movie);
        bs_library_movie_details_clear(&d);
    }
    return found;
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    search_state *s = screen->state;
    use_index(s, bs_core_search_index(core));
    bs_action action = event->action;

    /* Moving or choosing keeps the query and drops its selection; a press
     * Search does nothing with (Shift alone, whose capital letter types
     * over the selection next) leaves it (CS-3). */
    bool acts = bs_action_is_direction(action) || action == BS_ACTION_SELECT || action == BS_ACTION_PAGE_UP ||
                action == BS_ACTION_PAGE_DOWN;
    if (s->selected && acts) {
        s->selected = false;
        bs_core_model_changed(core);
    }
    if (action == BS_ACTION_BACK) /* the usual Back; Backspace deletes as text */
        return false;
    if (s->area == AREA_KEYBOARD) {
        if (action == BS_ACTION_SELECT) {
            if (event->from_enter && !s->on_screen) { /* Enter after typing: to the results */
                if (!s->hits.count)
                    return false;
                s->area = AREA_RESULTS;
                s->result = 0;
                return true;
            }
            press_key(s, s->key);
            s->on_screen = true;
            return true;
        }
        if (!bs_action_is_direction(action))
            return false;
        int next = key_move(s->key, action);
        if (next == ENTER_RESULTS) {
            if (!s->hits.count)
                return false;
            s->area = AREA_RESULTS;
            return true;
        }
        if (next < 0)
            return false;
        s->key = next;
        s->on_screen = true;
        return true;
    }
    /* Results. */
    if (action == BS_ACTION_SELECT) {
        const bs_search_hit *hit = &s->hits.items[s->result];
        /* Between a sync and the index's swap a hit may have just left the
         * Library: it opens nothing. */
        if (!still_in_library(core, hit))
            return false;
        if (hit->is_series) {
            bs_core_push_screen(core, BS_SCREEN_series_page, &(bs_series_page_params){.series_key = hit->key});
        } else {
            bs_core_push_screen(core, BS_SCREEN_movie_page, hit->key);
        }
        return true;
    }
    if (action == BS_ACTION_PAGE_UP || action == BS_ACTION_PAGE_DOWN) { /* pad LB/RB */
        int paged = bs_poster_grid_page(s->result, (int)s->hits.count, RESULT_COLUMNS, action);
        if (paged < 0)
            return false;
        s->result = paged;
        return true;
    }
    if (!bs_action_is_direction(action))
        return false;
    int next = bs_poster_grid_move(s->result, (int)s->hits.count, RESULT_COLUMNS, action);
    if (next >= 0) {
        s->result = next;
        return true;
    }
    if ((action == BS_ACTION_LEFT && s->result % RESULT_COLUMNS == 0) ||
        (action == BS_ACTION_UP && s->result < RESULT_COLUMNS)) {
        s->area = AREA_KEYBOARD; /* to the key it left */
        s->on_screen = true;
        return true;
    }
    return false;
}

/* "/" or the rail opened Search: the query shows selected, to type over. */
static void on_opened(bs_core *core, bs_screen *screen)
{
    search_state *s = screen->state;
    s->selected = s->query_len > 0;
    s->on_screen = false;
    bs_core_model_changed(core);
}

/* The focused result's information area (the same as its page's). */
static void build_info(const bs_core *core, const bs_search_hit *hit, bs_screen_model *model)
{
    sqlite3 *db = bs_core_library_db(core);
    if (hit->is_series) {
        bs_library_series series;
        bs_library_series_details d;
        if (bs_library_series_get(db, hit->key, &series, &d)) {
            bs_model_info *info = bs_model_set_info(model, BS_SUBJECT_SERIES, series.key, series.title);
            info->year = series.year;
            info->rating = d.rating;
            info->season_count = d.season_count;
            bs_model_info_set_text(&info->overview, d.overview);
            bs_model_info_set_text(&info->certification, d.certification);
            bs_model_info_set_image(info, BS_IMAGE_POSTER, series.poster);
            bs_model_info_set_image(info, BS_IMAGE_FANART, series.fanart);
            bs_model_info_set_image(info, BS_IMAGE_CLEARLOGO, series.clearlogo);
        }
        bs_library_series_free(&series);
        bs_library_series_details_clear(&d);
    } else {
        bs_library_movie movie;
        bs_library_movie_details d;
        if (bs_library_movie_get(db, hit->key, &movie, &d)) {
            bs_model_info *info = bs_model_set_info(model, BS_SUBJECT_MOVIE, movie.key, movie.title);
            info->year = movie.year;
            info->runtime_min = movie.runtime_min;
            info->rating = d.rating;
            bs_model_info_set_text(&info->overview, d.overview);
            bs_model_info_set_text(&info->certification, d.certification);
            bs_model_info_set_image(info, BS_IMAGE_POSTER, movie.poster);
            bs_model_info_set_image(info, BS_IMAGE_FANART, movie.fanart);
            bs_model_info_set_image(info, BS_IMAGE_CLEARLOGO, movie.clearlogo);
        }
        bs_library_movie_free(&movie);
        bs_library_movie_details_clear(&d);
    }
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    search_state *s = screen->state;
    use_index(s, bs_core_search_index_ready(core));

    int field = bs_model_add_section(model, BS_SECTION_ROW, "Search", 0);
    bs_model_item *query = bs_model_add_item(model, field, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
    if (s->query_len)
        bs_model_item_set_line(query, 0, "%s", s->query);
    query->selected = s->selected && s->query_len; /* drawn highlighted (Windows ticket 54) */

    int keyboard = bs_model_add_section(model, BS_SECTION_KEYBOARD, "Keyboard", KEY_COLUMNS);
    for (int k = 0; k < KEY_COUNT; k++) {
        char label[8];
        key_label(k, label);
        bs_model_item *item = bs_model_add_item(model, keyboard, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%s", label);
    }

    int results = bs_model_add_section(model, BS_SECTION_GRID, "Results", RESULT_COLUMNS);
    if (query_is_blank(s)) {
        bs_model_section_set_empty_text(model, results, "Search Movies and Series");
    } else {
        char *none = bs_xasprintf("No Movies or Series match \"%s\"", s->query);
        bs_model_section_set_empty_text(model, results, none);
        free(none);
    }
    for (size_t i = 0; i < s->hits.count; i++) {
        const bs_search_hit *h = &s->hits.items[i];
        bs_model_item *item = bs_model_add_item(model, results, BS_CARD_POSTER,
                                                h->is_series ? BS_SUBJECT_SERIES : BS_SUBJECT_MOVIE, h->key);
        bs_model_item_set_line(item, 0, "%s", h->title);
        if (h->year > 0)
            bs_model_item_set_line(item, 1, "%d", h->year);
        item->badge = bs_xstrdup(h->is_series ? "Series" : "Movie");
        if (!h->is_series) /* the can't-play mark (ticket 21) */
            item->unplayable = bs_library_unplayable(bs_core_library_db(core), BS_SUBJECT_MOVIE, h->key, NULL);
        bs_model_item_set_image(item, BS_IMAGE_POSTER, h->poster);
        bs_model_item_set_image(item, BS_IMAGE_FANART, h->fanart);
        bs_model_item_set_image(item, BS_IMAGE_CLEARLOGO, h->clearlogo);
    }
    model->focus = s->area == AREA_RESULTS ? (bs_focus){results, s->result} : (bs_focus){keyboard, s->key};
    if (s->hits.count)
        build_info(core, &s->hits.items[s->result], model);
}

/* The mouse (ticket 23): a key, or a result. */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)section;
    search_state *s = screen->state;
    use_index(s, bs_core_search_index(core));
    if (kind == BS_SECTION_KEYBOARD && item < KEY_COUNT) {
        s->area = AREA_KEYBOARD;
        s->key = item;
        return true;
    }
    if (kind == BS_SECTION_GRID && (size_t)item < s->hits.count) {
        s->area = AREA_RESULTS;
        s->result = item;
        return true;
    }
    return false;
}

const bs_screen_ops bs_screen_search = {
    .name = "search",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_text = on_text,
    .build_model = build_model,
    .on_focus = on_focus,
    .on_opened = on_opened,
};
