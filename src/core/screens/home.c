/*
 * Home (visual reference home-A-cinematic), the start screen: up to four
 * ROW sections in this order, each titled, empty rows left out
 * (home_rules.h has what goes in them):
 *
 *   Continue Watching        landscape cards; Select resumes at once
 *   Next Up                  landscape cards; Select plays at once
 *   Recently Added Episodes  landscape cards with "+N more"; Select opens
 *                            the Series page with that Episode focused
 *   Recently Added Movies    poster cards; Select opens the Movie page
 *
 * Landscape card lines: [0] the Series' (or Movie's) title, [1] "S2·E5 ·
 * Title" for an Episode. Poster cards: [0] title, [1] year.
 *
 * Focus starts on the first card of the first row. Left/Right move along a
 * row and Up/Down between rows, never wrapping; each row remembers its own
 * position. Left at the first card goes to the rail (the core routes it).
 * The information area follows focus: the focused card's Title, its
 * details and overview, and its art for the backdrop.
 *
 * Empty states (wayfinder 18), one section with no items and the sentence
 * as its empty text, and the rail holding focus (has_focus_target):
 *   - nothing in the Library: "Nothing to watch yet. ..."
 *   - all four rows empty: "Pick something from Movies or Series ..."
 *
 * A Next Up Episode that aired without a file past the grace period is a
 * Missing card (BS_CARD_MISSING, line [1] "S2·E3 missing"); Select opens its
 * Series page on that Episode.
 *
 *
 * After a sync or a mark (on_data_changed) focus stays on the same card if
 * it is still in its row, else on its Series' card in that row (the next
 * Episode), else on the nearest one (the same position). A row never
 * reorders while focus is in it (ticket 17): while Home is on screen, the
 * focused row keeps the order it had (cards that left it are dropped, a
 * Series' new card takes the place of its old one, other new ones go at its
 * end) until focus moves to another row or Home is shown again (on_shown),
 * and only then takes its real order, with focus still on the same card.
 * Rows focus isn't in simply reload. Home while it is hidden isn't
 * reloaded: the core reloads it as it is shown again, and then it takes its
 * real order (bs_core_change_while_hidden; playback's own change too, CS-1).
 *
 * Cards also come and go with only time passing (Codex KS01): the rules
 * give the next such wall time (bs_home_rows.next_change_ms), and the core
 * sends BS_CHANGE_CLOCK then, which reloads Home like a sync.
 *
 * Unplayable items (21) carry the can't-play mark (item->unplayable); the
 * rules already leave them out of Continue Watching and Recently Added,
 * and a Next Up card keeps its place with the mark.
 */
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/home_rules.h"
#include "core/log.h"
#include "core/screens/screen.h"
#include "core/screens/series_page.h"
#include "core/screens/title_model.h"
#include "core/tunables.h"
#include "core/util.h"

#define EMPTY_LIBRARY "Nothing to watch yet. Movies and Series appear here once Radarr and Sonarr have files."
#define EMPTY_ROWS "Pick something from Movies or Series to get started."

/* A row's section carries its bs_home_row_kind as row_id (screen_model.h). */
_Static_assert(BS_HOME_ROW_COUNT == BS_MODEL_HOME_ROW_IDS, "Home's row ids are its bs_home_row_kind values");

typedef struct home_state {
    bs_home_rows rows;
    int row;                    /* the focused row (bs_home_row_kind); -1 = nothing to focus */
    size_t col[BS_HOME_ROW_COUNT]; /* each row's position */
    /* The row held in its old order after a data change, -1 = none, and
     * the card keys (char *) of its real order meanwhile. */
    int held_row;
    bs_ptr_list fresh;
} home_state;

static size_t row_len(const home_state *h, int row) { return h->rows.rows[row].count; }

static const bs_home_card *focused_card(const home_state *h)
{
    return h->row >= 0 ? &h->rows.rows[h->row].cards[h->col[h->row]] : NULL;
}

static int first_row(const home_state *h)
{
    for (int r = 0; r < BS_HOME_ROW_COUNT; r++)
        if (row_len(h, r))
            return r;
    return -1;
}

/* A load that fails (logged by the query) keeps the rows Home had, with
 * no time boundary: an old one, already passed, would wake the core at
 * once again and again. */
static void load(bs_core *core, home_state *h)
{
    const bs_clock_port *clock = bs_core_ports(core)->clock;
    int64_t started = clock->monotonic_ms(clock->self);
    bs_home_rows rows;
    if (bs_home_rows_load(bs_core_library_db(core), bs_core_wall_ms(core), bs_core_config(core)->missing_grace_ms,
                          &rows)) {
        bs_home_rows_clear(&h->rows);
        h->rows = rows;
    } else {
        h->rows.next_change_ms = -1;
    }
    BS_LOG_D("home", "rows %zu/%zu/%zu/%zu in %lld ms", h->rows.rows[0].count, h->rows.rows[1].count,
             h->rows.rows[2].count, h->rows.rows[3].count, (long long)(clock->monotonic_ms(clock->self) - started));
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    (void)params;
    home_state *h = bs_xcalloc(1, sizeof *h);
    load(core, h);
    h->row = first_row(h);
    h->held_row = -1;
    screen->state = h;
}

static void leave(bs_core *core, bs_screen *screen)
{
    home_state *h = screen->state;
    bs_home_rows_clear(&h->rows);
    bs_ptr_list_clear(&h->fresh, free);
    free(h);
    screen->state = NULL;
}

/* The card keys of `row`, in order (char *, copies); and, if `series` is
 * not NULL, their Series keys alongside (NULL for a Movie). */
static void row_keys(const home_state *h, int row, bs_ptr_list *out, bs_ptr_list *series)
{
    *out = (bs_ptr_list){0};
    if (series)
        *series = (bs_ptr_list){0};
    for (size_t i = 0; i < row_len(h, row); i++) {
        const bs_home_card *c = &h->rows.rows[row].cards[i];
        bs_ptr_list_push(out, bs_xstrdup(c->key));
        if (series)
            bs_ptr_list_push(series, c->series_key ? bs_xstrdup(c->series_key) : NULL);
    }
}

static bool has_key(const bs_ptr_list *keys, const char *key)
{
    for (size_t k = 0; k < keys->count; k++)
        if (strcmp(keys->items[k], key) == 0)
            return true;
    return false;
}

/* Puts `row`'s cards in the order of `keys` (cards without a key there keep
 * their order, after the rest). With `series` (the Series key of each of
 * `keys`, or NULL), a card whose key is new takes the place of the gone
 * card of its Series: a Series' next Episode replaces the one marked or
 * watched. */
static void arrange(home_state *h, int row, const bs_ptr_list *keys, const bs_ptr_list *series)
{
    bs_home_row *r = &h->rows.rows[row];
    if (r->count < 2)
        return;
    bs_home_card *sorted = bs_xmalloc(r->count * sizeof *sorted);
    bool *taken = bs_xcalloc(r->count, sizeof *taken);
    size_t n = 0;
    for (size_t k = 0; k < keys->count; k++) {
        size_t found = r->count;
        for (size_t i = 0; found == r->count && i < r->count; i++)
            if (!taken[i] && strcmp(r->cards[i].key, keys->items[k]) == 0)
                found = i;
        const char *sk = series ? series->items[k] : NULL;
        for (size_t i = 0; sk && found == r->count && i < r->count; i++)
            if (!taken[i] && r->cards[i].series_key && strcmp(r->cards[i].series_key, sk) == 0 &&
                !has_key(keys, r->cards[i].key))
                found = i;
        if (found < r->count) {
            sorted[n++] = r->cards[found];
            taken[found] = true;
        }
    }
    for (size_t i = 0; i < r->count; i++)
        if (!taken[i])
            sorted[n++] = r->cards[i];
    memcpy(r->cards, sorted, r->count * sizeof *sorted);
    free(sorted);
    free(taken);
}

/* Focus left the held row, or Home is shown again: it takes its real
 * order, with focus on the same card. */
static void release_hold(home_state *h)
{
    int r = h->held_row;
    h->held_row = -1;
    if (r < 0 || !row_len(h, r)) {
        bs_ptr_list_clear(&h->fresh, free);
        return;
    }
    char *focused = bs_xstrdup(h->rows.rows[r].cards[h->col[r]].key);
    arrange(h, r, &h->fresh, NULL);
    bs_ptr_list_clear(&h->fresh, free);
    for (size_t i = 0; i < row_len(h, r); i++)
        if (strcmp(h->rows.rows[r].cards[i].key, focused) == 0)
            h->col[r] = i;
    free(focused);
}

/* After loading, while Home is on screen: the focused row keeps the order
 * it had (`shown`, with the Series keys `shown_series`), and its real order
 * waits in h->fresh. */
static void hold_row(home_state *h, int row, const bs_ptr_list *shown, const bs_ptr_list *shown_series)
{
    bs_ptr_list_clear(&h->fresh, free);
    h->held_row = -1;
    if (row < 0 || !row_len(h, row))
        return;
    row_keys(h, row, &h->fresh, NULL);
    arrange(h, row, shown, shown_series);
    bool moved = false;
    for (size_t i = 0; i < h->fresh.count; i++)
        moved |= strcmp(h->rows.rows[row].cards[i].key, h->fresh.items[i]) != 0;
    if (moved)
        h->held_row = row;
    else
        bs_ptr_list_clear(&h->fresh, free);
}

/* Keeps focus on the same card if it is still in the same row, else on the
 * card of the same Series in that row (its next Episode), else on the same
 * position in that row, else on the nearest row that has cards; and holds
 * the focused row's order while Home is on screen. A change made while Home
 * was hidden (reloaded as it is shown again, playback's own included)
 * doesn't hold: Home takes its real order (ticket 17). */
static void on_data_changed(bs_core *core, bs_screen *screen)
{
    home_state *h = screen->state;
    char *keys[BS_HOME_ROW_COUNT] = {0};
    char *series[BS_HOME_ROW_COUNT] = {0};
    for (int r = 0; r < BS_HOME_ROW_COUNT; r++)
        if (row_len(h, r)) {
            const bs_home_card *c = &h->rows.rows[r].cards[h->col[r]];
            keys[r] = bs_xstrdup(c->key);
            series[r] = c->series_key ? bs_xstrdup(c->series_key) : NULL;
        }
    int old_row = h->row;
    /* The core reloads Home at once only while it is on screen; a change
     * that came while it was hidden is applied as it is shown again. */
    bool shown = !bs_core_change_while_hidden(core);
    bs_ptr_list order = {0}, order_series = {0};
    if (shown && old_row >= 0)
        row_keys(h, old_row, &order, &order_series);
    load(core, h);
    hold_row(h, shown ? old_row : -1, &order, &order_series);
    bs_ptr_list_clear(&order, free);
    bs_ptr_list_clear(&order_series, free);
    for (int r = 0; r < BS_HOME_ROW_COUNT; r++) {
        size_t n = row_len(h, r);
        if (h->col[r] >= n)
            h->col[r] = n ? n - 1 : 0;
        bool kept = false;
        for (size_t i = 0; keys[r] && i < n; i++)
            if (strcmp(h->rows.rows[r].cards[i].key, keys[r]) == 0) {
                h->col[r] = i;
                kept = true;
            }
        for (size_t i = 0; !kept && series[r] && i < n; i++)
            if (h->rows.rows[r].cards[i].series_key && strcmp(h->rows.rows[r].cards[i].series_key, series[r]) == 0) {
                h->col[r] = i;
                kept = true;
            }
        free(keys[r]);
        free(series[r]);
    }
    if (old_row < 0 || row_len(h, old_row) == 0) {
        h->row = -1;
        /* The nearest row with cards, preferring the ones below. */
        for (int d = 0; old_row >= 0 && h->row < 0 && d < BS_HOME_ROW_COUNT; d++) {
            if (old_row + d < BS_HOME_ROW_COUNT && row_len(h, old_row + d))
                h->row = old_row + d;
            else if (old_row - d >= 0 && row_len(h, old_row - d))
                h->row = old_row - d;
        }
        if (h->row < 0)
            h->row = first_row(h);
    }
}

static bool select_card(bs_core *core, const home_state *h)
{
    const bs_home_card *c = focused_card(h);
    switch (h->row) {
    case BS_HOME_CONTINUE:
    case BS_HOME_NEXT_UP:
        if (c->missing) /* nothing to play: the Series page, on that Episode */
            bs_core_push_screen(core, BS_SCREEN_series_page,
                                &(bs_series_page_params){.series_key = c->series_key, .episode_key = c->key});
        else
            bs_core_play(core, &(bs_subject){c->kind, c->key}, false);
        return true;
    case BS_HOME_RECENT_EPISODES:
        bs_core_push_screen(core, BS_SCREEN_series_page,
                            &(bs_series_page_params){.series_key = c->series_key, .episode_key = c->key});
        return true;
    case BS_HOME_RECENT_MOVIES:
        bs_core_push_screen(core, BS_SCREEN_movie_page, c->key);
        return true;
    default:
        return false;
    }
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    home_state *h = screen->state;
    if (h->row < 0)
        return false;
    switch (event->action) {
    case BS_ACTION_SELECT:
        return select_card(core, h);
    case BS_ACTION_LEFT:
        if (h->col[h->row] == 0)
            return false; /* to the rail */
        h->col[h->row]--;
        return true;
    case BS_ACTION_RIGHT:
        if (h->col[h->row] + 1 < row_len(h, h->row))
            h->col[h->row]++;
        return true;
    case BS_ACTION_PAGE_UP: /* pad LB/RB (ticket 23): a screen of cards along the row */
    case BS_ACTION_PAGE_DOWN: {
        size_t col = h->col[h->row], last = row_len(h, h->row) - 1;
        if (event->action == BS_ACTION_PAGE_UP)
            h->col[h->row] = col > BS_ROW_PAGE_CARDS ? col - BS_ROW_PAGE_CARDS : 0;
        else
            h->col[h->row] = col + BS_ROW_PAGE_CARDS < last ? col + BS_ROW_PAGE_CARDS : last;
        return h->col[h->row] != col;
    }
    case BS_ACTION_FIRST: /* the ends of the focused row (CS-4) */
    case BS_ACTION_LAST: {
        int end = bs_action_list_end(event->action, (int)row_len(h, h->row));
        if (end < 0 || h->col[h->row] == (size_t)end)
            return false;
        h->col[h->row] = (size_t)end;
        return true;
    }
    case BS_ACTION_UP:
    case BS_ACTION_DOWN: {
        int step = event->action == BS_ACTION_UP ? -1 : 1;
        for (int r = h->row + step; r >= 0 && r < BS_HOME_ROW_COUNT; r += step)
            if (row_len(h, r)) {
                release_hold(h); /* focus leaves the row: now it may reorder */
                h->row = r;
                break;
            }
        return true; /* never wraps */
    }
    default:
        return false;
    }
}

static bs_title_facts home_facts(const bs_home_card *c)
{
    bs_title_facts f = {.kind = c->kind,
                        .key = c->key,
                        .title = c->title,
                        .year = c->year,
                        .runtime_min = c->runtime_min,
                        .rating = c->rating,
                        .certification = c->certification,
                        .overview = c->overview};
    for (int r = 0; r < BS_IMAGE_ROLE_COUNT; r++)
        f.images[r] = c->images[r];
    return f;
}

static void build_info(bs_screen_model *model, const bs_home_card *c)
{
    bs_title_facts facts = home_facts(c);
    bs_title_info(model, &facts);
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    (void)core;
    const home_state *h = screen->state;
    model->focus = (bs_focus){-1, -1};
    if (h->row < 0) {
        int s = bs_model_add_section(model, BS_SECTION_ROW, NULL, 0);
        bs_model_section_set_empty_text(model, s, h->rows.library_empty ? EMPTY_LIBRARY : EMPTY_ROWS);
        return;
    }
    for (int r = 0; r < BS_HOME_ROW_COUNT; r++) {
        const bs_home_row *row = &h->rows.rows[r];
        if (!row->count)
            continue;
        int s = bs_model_add_section(model, BS_SECTION_ROW, bs_home_row_title((bs_home_row_kind)r), 0);
        bs_model_section_set_row_id(model, s, r); /* stable whichever rows show (US-13) */
        bool posters = r == BS_HOME_RECENT_MOVIES;
        for (size_t i = 0; i < row->count; i++) {
            const bs_home_card *c = &row->cards[i];
            bs_model_item *item;
            if (posters) {
                bs_title_facts facts = home_facts(c);
                item = bs_title_poster_item(model, s, &facts);
                if (c->label)
                    bs_model_item_set_line(item, 1, "%s", c->label);
            } else {
                /* A landscape card's second line is the Episode label, not a year. */
                item = bs_model_add_item(model, s, c->missing ? BS_CARD_MISSING : BS_CARD_LANDSCAPE, c->kind, c->key);
                bs_model_item_set_line(item, 0, "%s", c->title);
                if (c->label)
                    bs_model_item_set_line(item, 1, "%s", c->label);
                for (int role = 0; role < BS_IMAGE_ROLE_COUNT; role++)
                    bs_model_item_set_image(item, (bs_image_role)role, c->images[role]);
            }
            item->progress = c->progress;
            item->runtime_min = c->runtime_min;
            /* The can't-play mark (ticket 21): Next Up keeps its card with it;
             * Continue Watching and Recently Added leave Unplayable items out. */
            item->unplayable = bs_library_unplayable(bs_core_library_db(core), c->kind, c->key, NULL);
            if (c->more > 0)
                item->badge = bs_xasprintf("+%d more", c->more);
        }
        if (r == h->row)
            model->focus = (bs_focus){s, (int)h->col[r]};
    }
    const bs_home_card *c = focused_card(h); /* h->row >= 0 here, so never NULL */
    if (c)
        build_info(model, c);
}

/* Codex KS01: when a card comes or goes with only time passing. */
static int64_t next_change_ms(const bs_screen *screen) { return ((const home_state *)screen->state)->rows.next_change_ms; }

static bool has_focus_target(const bs_core *core, const bs_screen *screen)
{
    (void)core;
    return ((const home_state *)screen->state)->row >= 0;
}

static void on_shown(bs_core *core, bs_screen *screen)
{
    (void)core;
    release_hold(screen->state);
}

/* The mouse (ticket 23): a card. Sections are the rows that have cards, in
 * order. */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    home_state *h = screen->state;
    if (kind != BS_SECTION_ROW || h->row < 0)
        return false;
    for (int r = 0, s = 0; r < BS_HOME_ROW_COUNT; r++) {
        if (!row_len(h, r))
            continue;
        if (s++ != section)
            continue;
        if ((size_t)item >= row_len(h, r))
            return false;
        if (r != h->row)
            release_hold(h); /* focus leaves the held row (ticket 17) */
        h->row = r;
        h->col[r] = (size_t)item;
        return true;
    }
    return false;
}

const bs_screen_ops bs_screen_home = {
    .name = "home",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .reloads_on = BS_CHANGE_WATCH | BS_CHANGE_TITLES | BS_CHANGE_UNPLAYABLE | BS_CHANGE_CLOCK,
    .build_model = build_model,
    .has_focus_target = has_focus_target,
    .on_shown = on_shown,
    .on_focus = on_focus,
    .next_change_ms = next_change_ms,
};
