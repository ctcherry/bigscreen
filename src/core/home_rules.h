/*
 * Home's rows (Library Rules, wayfinder 04): Continue Watching, Next Up,
 * Recently Added Episodes and Recently Added Movies, in that order.
 *
 * Two layers:
 *   - bs_home_decide: the rules themselves, pure, over plain inputs and the
 *     wall time passed in. It picks which Titles go in which row, in what
 *     order, after the cross-row dedup and the cap.
 *   - bs_home_rows_load: gathers those inputs from the stores (read-only,
 *     bs_library_activity_load's three statements, and the Unplayable
 *     marks) and turns the picks into cards the Home screen shows as they
 *     are.
 * Neither reads the Clock or writes anything.
 *
 * The rules:
 *   Continue Watching: Movies with a Resume Point that aren't Watched, and
 *     per Series at most one Episode with a Resume Point (its most recently
 *     played). The Series leaves the row when a later regular Episode
 *     became Watched after that Resume Point was set. Most recently played
 *     first.
 *   Next Up: per Series, bs_next_up_index's Episode. The Series qualifies
 *     when its Follow State isn't Ignored and it is Following, or its last
 *     watch activity is within BS_NEXT_UP_WINDOW_DAYS, or the Next Up
 *     Episode arrived after its last watch activity. An Episode without a
 *     file shows as a Missing card once it aired longer ago than the
 *     grace period (config missing_grace), else the Series is left out. Ordered by the later of the last activity and the
 *     Episode's Arrival, newest first.
 *   Recently Added: Arrival within BS_RECENTLY_ADDED_WINDOW_DAYS, not
 *     Watched, Series not Ignored. One Episode card per Series: its
 *     earliest new unwatched Episode (regular Seasons in order, specials
 *     after them), with "+N more" for the rest; ordered by the Series'
 *     newest Arrival. Movies one card each, newest first.
 *   Dedup per Series and Movie: Continue Watching > Next Up > Recently
 *     Added, against every Title that qualifies for the higher row (before
 *     its cap), so a partly watched Title never shows as Recently Added.
 *   Each row is capped at BS_HOME_ROW_CAP cards.
 *   Unplayable items (ticket 21) are left out of Continue Watching and
 *     Recently Added: bs_home_unplayable is the hook.
 */
#ifndef BS_HOME_RULES_H
#define BS_HOME_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sqlite3.h>

#include "core/library.h"
#include "core/screen_model.h"
#include "core/tunables.h"

typedef enum bs_home_row_kind {
    BS_HOME_CONTINUE,
    BS_HOME_NEXT_UP,
    BS_HOME_RECENT_EPISODES,
    BS_HOME_RECENT_MOVIES,
    BS_HOME_ROW_COUNT
} bs_home_row_kind;

/* The row's heading ("Continue Watching", ...). */
const char *bs_home_row_title(bs_home_row_kind row);

/* ---- The rules (pure) ------------------------------------------------------ */

/* When things happened to one Movie or Episode, from state.db. 0 = never
 * or unknown, except arrival_ms where -1 = unknown. */
typedef bs_library_times bs_home_times;

typedef struct bs_home_movie_input {
    const char *key;
    bs_watch_state watch;
    bs_home_times times;
    bool unplayable; /* bs_home_unplayable */
} bs_home_movie_input;

typedef struct bs_home_series_input {
    const char *key;
    bs_follow_state follow;
    /* The last watch activity (an Episode becoming Watched or getting a
     * Resume Point, played or marked); 0 = none. */
    int64_t last_activity_ms;
    /* bs_library_series_episodes' list, with each Episode's times and
     * Unplayable flag alongside (same index). */
    const bs_library_episode *episodes;
    const bs_home_times *times;
    const bool *unplayable;
    size_t count;
} bs_home_series_input;

typedef struct bs_home_input {
    /* How long after airing an Episode with no file may go before Next Up
     * shows it as a Missing card (config missing_grace). */
    int64_t missing_grace_ms;
    const bs_home_movie_input *movies;
    size_t movie_count;
    const bs_home_series_input *series;
    size_t series_count;
} bs_home_input;

/* One card's worth of decision. */
typedef struct bs_home_pick {
    bs_subject_kind kind; /* BS_SUBJECT_MOVIE or BS_SUBJECT_EPISODE */
    size_t source;        /* index into movies or series */
    size_t episode;       /* Episodes: index into that Series' episodes */
    int more;             /* Recently Added Episodes: further new Episodes */
    int64_t order_ms;     /* what the row is sorted by, newest first */
    bool missing;         /* Next Up: the Episode has no file and is past the grace period */
} bs_home_pick;

typedef struct bs_home_picks {
    bs_home_pick items[BS_HOME_ROW_COUNT][BS_HOME_ROW_CAP];
    size_t count[BS_HOME_ROW_COUNT];
    /* The earliest wall time after now_ms at which the rules could pick
     * differently with nothing in the stores changed (Codex KS01): a
     * Missing card's grace period ending, an Arrival of a shown Recently
     * Added card leaving the window (Codex R2S2: not one beyond the row's
     * cap), a last watch activity leaving the Next Up window.
     * -1 = none. */
    int64_t next_change_ms;
} bs_home_picks;

void bs_home_decide(const bs_home_input *in, int64_t now_ms, bs_home_picks *out);

/* Ticket 21's hook: whether this Movie or Episode is known to be
 * Unplayable (bs_library_unplayable). */
bool bs_home_unplayable(sqlite3 *db, bs_subject_kind kind, const char *key);

/* ---- From the stores ------------------------------------------------------- */

/* A card as Home shows it. Episodes carry their Series' title and art. */
typedef struct bs_home_card {
    bs_subject_kind kind;
    char *key;        /* the Movie's or Episode's outside id */
    char *series_key; /* Episodes; NULL for Movies */
    char *title;      /* the Movie's or Series' title */
    char *label;      /* Episodes: "S2·E5 · Title", "S1·E1–E2 · Title"; NULL for Movies */
    int year;         /* 0 = unknown */
    int runtime_min;  /* the Movie's or Episode's (a multi-episode file's sum); 0 = unknown */
    double rating;    /* < 0 = none */
    char *certification;
    char *overview;   /* the Movie's; the Episode's, else its Series' */
    char *images[BS_IMAGE_ROLE_COUNT];
    double progress;  /* the Resume Point fraction; 0 = none */
    int more;         /* "+N more" */
    bool missing;     /* a Missing card: label reads "S2·E3 missing" */
} bs_home_card;

typedef struct bs_home_row {
    bs_home_card *cards;
    size_t count;
} bs_home_row;

typedef struct bs_home_rows {
    bs_home_row rows[BS_HOME_ROW_COUNT];
    bool library_empty; /* no Movie and no Series in the Library */
    int64_t next_change_ms; /* bs_home_picks' (wall time); -1 = none */
} bs_home_rows;

/* Loads every row at wall time `now_ms`. Returns false (and empty rows) if
 * a query failed. */
bool bs_home_rows_load(sqlite3 *db, int64_t now_ms, int64_t missing_grace_ms, bs_home_rows *out);
void bs_home_rows_clear(bs_home_rows *rows);

#endif
