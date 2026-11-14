/* Home's rows from joined statements (design D-stalls, section 5): what
 * bs_home_rows_load gathers with bs_library_activity_load's three
 * statements is what the old per-Series gather gave, on random messy
 * catalogs (gen.h); and bs_library_series_brief, which Home's Episode
 * cards read, is bs_library_series_get without its three computed fields.
 * Real catalog.db and state.db in a temp folder, no core. */
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "../tools/gen.h"
#include "core/home_rules.h"
#include "core/library.h"
#include "core/log.h"
#include "core/tunables.h"
#include "core/util.h"
#include "harness_os.h"

/* ---- The reference: Home's inputs gathered the old way ---------------------- */

/* key -> times, from the union over the four state.db tables that
 * bs_home_rows_load used before the joined statements. */
typedef struct ref_entry {
    char *key;
    bs_home_times times;
    int64_t activity_ms;
} ref_entry;

typedef struct ref_times {
    ref_entry *items;
    size_t count;
} ref_times;

static int64_t column_or(sqlite3_stmt *st, int col, int64_t fallback)
{
    return sqlite3_column_type(st, col) == SQLITE_NULL ? fallback : sqlite3_column_int64(st, col);
}

static void ref_times_load(sqlite3 *db, ref_times *t)
{
    *t = (ref_times){0};
    sqlite3_stmt *st;
    CHECK(sqlite3_prepare_v2(db,
                             "SELECT key, max(lp), max(wa), max(ar), max(ac) FROM ("
                             "  SELECT key, last_played_ms AS lp, watched_at_ms AS wa, NULL AS ar, NULL AS ac"
                             "   FROM watch_state"
                             "  UNION ALL SELECT key, NULL, NULL, arrival_ms, NULL FROM movie_arrival"
                             "  UNION ALL SELECT key, NULL, NULL, arrival_ms, NULL FROM episode_arrival"
                             "  UNION ALL SELECT key, NULL, NULL, NULL, last_activity_ms FROM series_state"
                             ") GROUP BY key ORDER BY key",
                             -1, &st, NULL) == SQLITE_OK);
    size_t cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (t->count == cap) {
            cap = cap ? cap * 2 : 256;
            t->items = bs_xrealloc(t->items, cap * sizeof *t->items);
        }
        t->items[t->count++] = (ref_entry){
            .key = bs_xstrdup((const char *)sqlite3_column_text(st, 0)),
            .times = {column_or(st, 1, 0), column_or(st, 2, 0), column_or(st, 3, -1)},
            .activity_ms = column_or(st, 4, 0),
        };
    }
    sqlite3_finalize(st);
}

static void ref_times_clear(ref_times *t)
{
    for (size_t i = 0; i < t->count; i++)
        free(t->items[i].key);
    free(t->items);
}

static int compare_entry(const void *key, const void *entry) { return strcmp(key, ((const ref_entry *)entry)->key); }

static const ref_entry *ref_find(const ref_times *t, const char *key)
{
    return t->count ? bsearch(key, t->items, t->count, sizeof *t->items, compare_entry) : NULL;
}

static bs_home_times ref_times_of(const ref_times *t, const char *key)
{
    const ref_entry *e = ref_find(t, key);
    return e ? e->times : (bs_home_times){0, 0, -1};
}

/* Appends one card as "key+more" (and "!" when Missing) to a row's text. */
static void add_card(char **row, const char *key, int more, bool missing)
{
    char *next = bs_xasprintf("%s%s%s+%d%s", *row, **row ? " | " : "", key, more, missing ? "!" : "");
    free(*row);
    *row = next;
}

/* Each row as text, from bs_home_decide over inputs gathered with the
 * public list functions; `library_empty` as the loader sets it. */
static void reference_rows(sqlite3 *db, int64_t now_ms, int64_t grace_ms, char *rows[BS_HOME_ROW_COUNT],
                           bool *library_empty)
{
    bs_library_movies movies;
    bs_library_series_list series;
    ref_times times;
    CHECK(bs_library_movies_az(db, &movies));
    CHECK(bs_library_series_az(db, &series));
    ref_times_load(db, &times);
    *library_empty = movies.count == 0 && series.count == 0;

    bs_home_movie_input *mi = bs_xcalloc(movies.count + 1, sizeof *mi);
    for (size_t i = 0; i < movies.count; i++) {
        const bs_library_movie *m = &movies.items[i];
        mi[i] = (bs_home_movie_input){m->key, m->watch, ref_times_of(&times, m->key),
                                      bs_library_unplayable(db, BS_SUBJECT_MOVIE, m->key, NULL)};
    }
    bs_library_episodes *eps = bs_xcalloc(series.count + 1, sizeof *eps);
    bs_home_series_input *si = bs_xcalloc(series.count + 1, sizeof *si);
    for (size_t s = 0; s < series.count; s++) {
        const char *key = series.items[s].key;
        CHECK(bs_library_series_episodes(db, key, now_ms, &eps[s]));
        size_t n = eps[s].count;
        bs_home_times *t = bs_xcalloc(n + 1, sizeof *t);
        bool *unplayable = bs_xcalloc(n + 1, sizeof *unplayable);
        const ref_entry *own = ref_find(&times, key);
        int64_t activity = own ? own->activity_ms : 0;
        for (size_t e = 0; e < n; e++) {
            const bs_library_episode *ep = &eps[s].items[e];
            t[e] = ref_times_of(&times, ep->key);
            unplayable[e] = bs_library_unplayable(db, BS_SUBJECT_EPISODE, ep->key, NULL);
            if (t[e].watched_at_ms > activity)
                activity = t[e].watched_at_ms;
            if ((ep->watch.resume_ms > 0 || ep->watch.watched) && t[e].last_played_ms > activity)
                activity = t[e].last_played_ms;
        }
        si[s] = (bs_home_series_input){key, bs_library_follow_state(db, key), activity, eps[s].items, t, unplayable, n};
    }

    bs_home_picks *picks = bs_xcalloc(1, sizeof *picks);
    bs_home_decide(&(bs_home_input){grace_ms, mi, movies.count, si, series.count}, now_ms, picks);
    for (int r = 0; r < BS_HOME_ROW_COUNT; r++) {
        rows[r] = bs_xstrdup("");
        for (size_t i = 0; i < picks->count[r]; i++) {
            const bs_home_pick *p = &picks->items[r][i];
            const char *key = p->kind == BS_SUBJECT_MOVIE ? movies.items[p->source].key
                                                          : eps[p->source].items[p->episode].key;
            add_card(&rows[r], key, p->more, p->missing);
        }
    }
    free(picks);
    for (size_t s = 0; s < series.count; s++) {
        free((void *)si[s].times);
        free((void *)si[s].unplayable);
        bs_library_episodes_clear(&eps[s]);
    }
    free(si);
    free(eps);
    free(mi);
    ref_times_clear(&times);
    bs_library_series_list_clear(&series);
    bs_library_movies_clear(&movies);
}

/* ---- Helpers ---------------------------------------------------------------- */

static char *root;

static void quiet(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self;
    if (level <= BS_LOG_WARN)
        fprintf(stderr, "%s: %s\n", module, message);
}

/* A messy random catalog for `seed`, with a few Unplayable marks on real
 * files and one on a file that is gone. */
static sqlite3 *messy_catalog(int seed)
{
    rng_state = 88172645463325252ULL * (unsigned long long)seed + 12345;
    sqlite3 *db = gen_open(root);
    gen_fill(db, 30 + seed * 7, 20 + seed * 3, 14 + seed % 30, true);
    /* Marks name their file (catalog migration 6, D-stalls step 5). */
    ex(db, "INSERT OR IGNORE INTO unplayable (path, size, date_added_ms, reason, kind, key, source_path)"
           " SELECT replace(file_path, '/data', '/mnt/share'), coalesce(file_size, -1),"
           "        coalesce(file_date_added_ms, -1), 'not_there', 'movie', key, file_path FROM movie"
           "  WHERE has_file = 1 AND file_path IS NOT NULL AND radarr_id % 9 = 0;"
           "INSERT OR IGNORE INTO unplayable (path, size, date_added_ms, reason, kind, key, source_path)"
           " SELECT replace(f.path, '/data', '/mnt/share'), coalesce(f.size, -1), coalesce(f.date_added_ms, -1),"
           "        'damaged', 'episode',"
           "        (SELECT e.key FROM episode e WHERE e.series_key = f.series_key"
           "          AND e.episode_file_id = f.sonarr_id ORDER BY e.key LIMIT 1), f.path"
           "   FROM episode_file f WHERE f.sonarr_id % 11 = 0 AND EXISTS (SELECT 1 FROM episode e"
           "    WHERE e.series_key = f.series_key AND e.episode_file_id = f.sonarr_id);"
           "INSERT INTO unplayable (path, size, date_added_ms, reason, kind, key, source_path)"
           " VALUES ('/mnt/share/gone.mkv', 1, 2, 'x', 'movie', 'tmdb:0', '/data/gone.mkv')");
    return db;
}

static bool same_text(const char *a, const char *b) { return (!a && !b) || (a && b && strcmp(a, b) == 0); }

/* ---- Tests -------------------------------------------------------------------- */

static void test_home_rows_equal_the_reference_gather_on_random_catalogs(void)
{
    size_t cards = 0, rows_with_cards = 0, missing = 0, more = 0;
    for (int seed = 1; seed <= 40; seed++) {
        sqlite3 *db = messy_catalog(seed);
        for (int g = 0; g < 2; g++) {
            int64_t grace = g ? 30 * DAY : 3 * DAY;
            char *want[BS_HOME_ROW_COUNT];
            bool want_empty;
            reference_rows(db, NOW_MS, grace, want, &want_empty);
            bs_home_rows got;
            CHECK(bs_home_rows_load(db, NOW_MS, grace, &got));
            CHECK(got.library_empty == want_empty);
            for (int r = 0; r < BS_HOME_ROW_COUNT; r++) {
                char *text = bs_xstrdup("");
                for (size_t i = 0; i < got.rows[r].count; i++) {
                    const bs_home_card *c = &got.rows[r].cards[i];
                    add_card(&text, c->key, c->more, c->missing);
                    missing += c->missing;
                    more += c->more > 0;
                }
                if (strcmp(text, want[r]) != 0)
                    fprintf(stderr, "seed %d, grace %d, row %d\n", seed, g, r);
                CHECK_STR(text, want[r]);
                cards += got.rows[r].count;
                rows_with_cards += got.rows[r].count > 0;
                free(text);
                free(want[r]);
            }
            bs_home_rows_clear(&got);
        }
        sqlite3_close(db);
    }
    /* The catalogs reach every row and both kinds of badge. */
    CHECK(rows_with_cards > 200);
    CHECK(cards > 2000);
    CHECK(missing > 0);
    CHECK(more > 0);
}

static void test_series_brief_equals_series_get_without_the_three_computed_fields(void)
{
    sqlite3 *db = messy_catalog(17);
    bs_library_series_list all;
    CHECK(bs_catalog_series_az(db, &all));
    size_t in_library = 0, outside = 0, watched = 0, followed = 0, with_seasons = 0;
    for (size_t i = 0; i < all.count; i++) {
        bs_library_series a, b;
        bs_library_series_details ad, bd;
        bool got = bs_library_series_get(db, all.items[i].key, &a, &ad);
        bool brief = bs_library_series_brief(db, all.items[i].key, &b, &bd);
        CHECK(got == brief);
        if (got) {
            in_library++;
            CHECK_STR(b.key, a.key);
            CHECK_STR(b.title, a.title);
            CHECK_INT(b.year, a.year);
            CHECK_INT(b.sonarr_id, a.sonarr_id);
            CHECK(same_text(b.poster, a.poster));
            CHECK(same_text(b.fanart, a.fanart));
            CHECK(same_text(b.clearlogo, a.clearlogo));
            CHECK_INT(b.letter, a.letter);
            CHECK(same_text(bd.overview, ad.overview));
            CHECK_NUM(bd.rating, ad.rating, 0);
            CHECK(same_text(bd.certification, ad.certification));
            /* The three it leaves out. */
            CHECK(!b.watched);
            CHECK_INT(bd.season_count, 0);
            CHECK_INT(bd.follow, BS_FOLLOW_AUTOMATIC);
            watched += a.watched;
            followed += ad.follow != BS_FOLLOW_AUTOMATIC;
            with_seasons += ad.season_count > 0;
        } else {
            outside++;
            CHECK(b.key == NULL);
        }
        bs_library_series_free(&a);
        bs_library_series_free(&b);
        bs_library_series_details_clear(&ad);
        bs_library_series_details_clear(&bd);
    }
    /* The catalog has Series where the three differ, and some outside. */
    CHECK(in_library > 0);
    CHECK(outside > 0);
    CHECK(watched > 0);
    CHECK(followed > 0);
    CHECK(with_seasons > 0);
    bs_library_series_list_clear(&all);
    sqlite3_close(db);
}

/* Codex KS01: the rules give the wall time at which they would pick
 * differently with nothing else changed: the first millisecond past a
 * window or the grace period, the earliest of them. */
static void test_the_rules_give_the_wall_time_of_their_next_change(void)
{
    const int64_t now = 1794182400000LL, day = 24LL * 60 * 60 * 1000;
    char k1[] = "e1", k2[] = "e2";
    bs_library_episode eps[2] = {
        {.key = k1, .season = 1, .number = 1, .air_ms = -1, .file_id = 1, .status = BS_EPISODE_PLAYABLE,
         .watch = {.watched = true}},
        {.key = k2, .season = 1, .number = 2, .air_ms = -1, .file_id = 2, .status = BS_EPISODE_PLAYABLE},
    };
    bs_home_times times[2] = {{.arrival_ms = -1}, {.arrival_ms = -1}};
    bool unplayable[2] = {false, false};
    /* Next Up through its last watch activity, 100 days ago. */
    bs_home_series_input series = {"s", BS_FOLLOW_AUTOMATIC, now - 100 * day, eps, times, unplayable, 2};
    bs_home_input in = {3 * day, NULL, 0, &series, 1};
    bs_home_picks *picks = bs_xcalloc(1, sizeof *picks);
    bs_home_decide(&in, now, picks);
    CHECK_INT(picks->count[BS_HOME_NEXT_UP], 1);
    CHECK(picks->next_change_ms == now - 100 * day + BS_NEXT_UP_WINDOW_DAYS * day + 1);

    /* A Movie that arrived 29 days ago leaves Recently Added sooner. */
    bs_home_movie_input movie = {"m", {0}, {.arrival_ms = now - 29 * day}, false};
    in.movies = &movie;
    in.movie_count = 1;
    bs_home_decide(&in, now, picks);
    CHECK_INT(picks->count[BS_HOME_RECENT_MOVIES], 1);
    CHECK(picks->next_change_ms == now - 29 * day + BS_RECENTLY_ADDED_WINDOW_DAYS * day + 1);

    /* Next Up without a file, aired an hour ago (no Movie): the Missing
     * card's time, its grace period's end. */
    in.movie_count = 0;
    eps[1].file_id = 0;
    eps[1].status = BS_EPISODE_MISSING;
    eps[1].air_ms = now - 60 * 60 * 1000;
    bs_home_decide(&in, now, picks);
    CHECK_INT(picks->count[BS_HOME_NEXT_UP], 0);
    CHECK(picks->next_change_ms == now - 60 * 60 * 1000 + 3 * day + 1);
    /* Or not aired yet: the same, from its air time. */
    eps[1].status = BS_EPISODE_UNAIRED;
    eps[1].air_ms = now + day;
    bs_home_decide(&in, now, picks);
    CHECK(picks->next_change_ms == now + day + 3 * day + 1);

    /* Followed, with nothing time-bound left: none. */
    series.follow = BS_FOLLOW_FOLLOWING;
    eps[1].file_id = 2;
    eps[1].status = BS_EPISODE_PLAYABLE;
    bs_home_decide(&in, now, picks);
    CHECK_INT(picks->count[BS_HOME_NEXT_UP], 1);
    CHECK(picks->next_change_ms == -1);
    free(picks);
}

/* Codex R2S2: only a Recently Added card that is shown gives its window's
 * end; the Titles beyond BS_HOME_ROW_CAP change nothing when they leave. */
static void test_only_shown_recently_added_cards_give_their_window_end(void)
{
    enum { N = BS_HOME_ROW_CAP + 5 };
    const int64_t now = 1794182400000LL, day = 24LL * 60 * 60 * 1000, hour = 60LL * 60 * 1000;
    const int64_t window = BS_RECENTLY_ADDED_WINDOW_DAYS * day;
    /* Arrivals an hour apart, the newest 10 days ago; the oldest shown is the cap's last. */
    const int64_t oldest_shown = now - 10 * day - (BS_HOME_ROW_CAP - 1) * hour;
    bs_home_movie_input movies[N];
    bs_library_episode eps[N];
    bs_home_times times[N];
    bs_home_series_input series[N];
    bool unplayable[N] = {false};
    char keys[N][16];
    for (int i = 0; i < N; i++) {
        snprintf(keys[i], sizeof keys[i], "k%d", i);
        times[i] = (bs_home_times){.arrival_ms = now - 10 * day - i * hour};
        movies[i] = (bs_home_movie_input){keys[i], {0}, times[i], false};
        eps[i] = (bs_library_episode){.key = keys[i], .season = 1, .number = 1, .air_ms = -1, .file_id = i + 1,
                                      .status = BS_EPISODE_PLAYABLE};
        series[i] = (bs_home_series_input){keys[i], BS_FOLLOW_AUTOMATIC, 0, &eps[i], &times[i], &unplayable[i], 1};
    }
    bs_home_picks *picks = bs_xcalloc(1, sizeof *picks);

    bs_home_input in = {3 * day, movies, N, NULL, 0};
    bs_home_decide(&in, now, picks);
    CHECK_INT(picks->count[BS_HOME_RECENT_MOVIES], BS_HOME_ROW_CAP);
    CHECK(picks->next_change_ms == oldest_shown + window + 1);

    in = (bs_home_input){3 * day, NULL, 0, series, N};
    bs_home_decide(&in, now, picks);
    CHECK_INT(picks->count[BS_HOME_RECENT_EPISODES], BS_HOME_ROW_CAP);
    CHECK(picks->next_change_ms == oldest_shown + window + 1);

    /* A shown card's older Episode (counted in "+N more") still gives its end. */
    bs_library_episode two[2] = {eps[0], eps[0]};
    two[1].number = 2;
    two[1].file_id = 100;
    bs_home_times two_times[2] = {times[0], {.arrival_ms = now - 25 * day}};
    bool two_unplayable[2] = {false, false};
    series[0] = (bs_home_series_input){keys[0], BS_FOLLOW_AUTOMATIC, 0, two, two_times, two_unplayable, 2};
    bs_home_decide(&in, now, picks);
    CHECK_INT(picks->items[BS_HOME_RECENT_EPISODES][0].more, 1);
    CHECK(picks->next_change_ms == now - 25 * day + window + 1);
    free(picks);
}

static void begin(void)
{
    root = harness_os_temp_root();
    bs_log_set_sink(quiet, NULL);
}

static void end(void)
{
    bs_log_set_sink(NULL, NULL);
    harness_os_remove_tree(root);
    free(root);
    root = NULL;
}

#define RUN_IN_DIR(fn)                                                                     \
    do {                                                                                   \
        begin();                                                                           \
        RUN(fn);                                                                           \
        end();                                                                             \
    } while (0)

int main(void)
{
    RUN_IN_DIR(test_home_rows_equal_the_reference_gather_on_random_catalogs);
    RUN_IN_DIR(test_series_brief_equals_series_get_without_the_three_computed_fields);
    RUN(test_the_rules_give_the_wall_time_of_their_next_change);
    RUN(test_only_shown_recently_added_cards_give_their_window_end);
    return test_report();
}
