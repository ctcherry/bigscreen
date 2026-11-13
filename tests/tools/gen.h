/*
 * A synthetic catalog.db and state.db of the reviewers' sizes (design
 * D-stalls, lifted from its probe programs), for the Home equivalence test
 * (tests/core/test_home_rules.c) and the benchmarks (tests/tools/bench_*.c).
 *
 *     sqlite3 *db = gen_open(dir);          // fresh stores in `dir`, state attached
 *     gen_fill(db, movies, series, episodes_per_series, messy);
 *
 * `messy` makes the shapes the rules care about (ties in every time,
 * specials, Missing Episodes, multi-episode files, all three Follow States,
 * Titles outside the Library); otherwise it is the reviewers' shape. The
 * catalog is the same for the same rng_state. Header-only: each includer
 * gets its own copy.
 */
#ifndef BS_TEST_GEN_H
#define BS_TEST_GEN_H
#include <sqlite3.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/store/db.h"

static inline void ex(sqlite3 *db, const char *sql)
{
    char *err = NULL;
    if (sqlite3_exec(db, sql, 0, 0, &err) != SQLITE_OK) {
        fprintf(stderr, "sql failed: %s\n  %s\n", err, sql);
        exit(9);
    }
}

static unsigned long long rng_state = 88172645463325252ULL;
static inline unsigned rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (unsigned)(rng_state >> 11);
}

#define NOW_MS 1794000000000LL /* a wall time in Nov 2026 */
#define DAY (24LL * 3600 * 1000)

static inline sqlite3 *gen_open(const char *dir)
{
    char cpath[1024], spath[1024], *err = NULL;
    snprintf(cpath, sizeof cpath, "%s/catalog.db", dir);
    snprintf(spath, sizeof spath, "%s/state.db", dir);
    remove(cpath);
    remove(spath);
    sqlite3 *db = bs_db_open(cpath, BS_PATH_POSIX, bs_catalog_migrations, bs_catalog_migration_count, true, &err);
    sqlite3 *sdb = bs_db_open(spath, BS_PATH_POSIX, bs_state_migrations, bs_state_migration_count, false, &err);
    if (!db || !sdb) {
        fprintf(stderr, "open: %s\n", err);
        exit(9);
    }
    sqlite3_close(sdb);
    if (!bs_db_attach(db, spath, "state", &err)) {
        fprintf(stderr, "attach: %s\n", err);
        exit(9);
    }
    return db;
}

/* `messy`: random watch state, arrivals, follow states, specials, missing
 * episodes, multi-episode files, ties in times (for the equivalence run).
 * Otherwise the reviewers' shape: realistic JSON sizes, Next Up full. */
static inline void gen_fill(sqlite3 *db, int NM, int NS, int EPS, bool messy)
{
    static char raw[4001];
    memset(raw, 'x', 4000);
    ex(db, "BEGIN");
    sqlite3_stmt *st, *ep, *ef, *ws, *ma, *ea, *ss;
    sqlite3_prepare_v2(db,
                       "INSERT INTO movie (key, radarr_id, title, sort_title, original_title, alternate_titles, year,"
                       " overview, runtime_min, rating, monitored, has_file, file_path, file_size, file_date_added_ms,"
                       " poster_token, fanart_token, raw_json)"
                       " VALUES (?1, ?2, ?3, ?4, ?5, ?6, 2001, 'An overview.', 100, 7.5, 1, ?8, ?9, 1000, 5, 'p', 'f', ?7)",
                       -1, &st, 0);
    sqlite3_prepare_v2(db, "INSERT INTO watch_state (key, watched, resume_ms, duration_ms, last_played_ms, watched_at_ms)"
                           " VALUES (?1, ?2, ?3, ?4, ?5, ?6)", -1, &ws, 0);
    sqlite3_prepare_v2(db, "INSERT INTO movie_arrival (key, has_file, arrival_ms) VALUES (?1, 1, ?2)", -1, &ma, 0);
    sqlite3_prepare_v2(db, "INSERT INTO episode_arrival (key, has_file, arrival_ms) VALUES (?1, 1, ?2)", -1, &ea, 0);
    sqlite3_prepare_v2(db, "INSERT INTO series_state (key, follow_state, last_activity_ms) VALUES (?1, ?2, ?3)", -1, &ss, 0);
    for (int i = 0; i < NM; i++) {
        char key[32], title[128], sortt[128], path[200];
        snprintf(key, sizeof key, "tmdb:%d", i);
        if (messy && i % 7 == 0) /* same sort title, to exercise the A-Z tie-break */
            snprintf(title, sizeof title, "Twin Movie");
        else if (i % 10 == 3)
            snprintf(title, sizeof title, "The Fabulous Movie %d: Électric Boogaloo & Friends", i);
        else
            snprintf(title, sizeof title, "The Fabulous Movie %d: Electric Boogaloo & Friends", i);
        snprintf(sortt, sizeof sortt, "%s", title + (strncmp(title, "The ", 4) == 0 ? 4 : 0));
        snprintf(path, sizeof path, "/data/movies/Movie %05d (2020)/Movie %05d (2020) Bluray-1080p.mkv", i, i);
        bool has_file = !messy || rnd() % 10 != 0;
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 2, i);
        sqlite3_bind_text(st, 3, title, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 4, sortt, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 5, i % 3 ? "Le Film Fabuleux" : "The Fab Film", -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 6,
                          i % 4 ? "[\"Fab Movie\",\"The fabulous film\",\"A Fabulous Picture\",\"Il film favoloso\"]"
                                : "[\"Fab Movie\",\"Der fabelhafte Film\",\"La película fabulosa\",\"Il film favoloso\"]",
                          -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 7, raw, 3500, SQLITE_STATIC);
        sqlite3_bind_int(st, 8, has_file);
        if (has_file)
            sqlite3_bind_text(st, 9, path, -1, SQLITE_TRANSIENT);
        else
            sqlite3_bind_null(st, 9);
        if (sqlite3_step(st) != SQLITE_DONE) {
            fprintf(stderr, "ins movie: %s\n", sqlite3_errmsg(db));
            exit(9);
        }
        sqlite3_reset(st);
        unsigned r = rnd() % 100;
        int lim_watched = messy ? 30 : 40, lim_resume = messy ? 45 : 41;
        if (r < (unsigned)lim_resume) {
            bool watched = r < (unsigned)lim_watched;
            int64_t t = NOW_MS - (int64_t)(rnd() % (messy ? 6 : 200)) * DAY; /* messy: few distinct times = ties */
            sqlite3_bind_text(ws, 1, key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(ws, 2, watched);
            if (watched && !(messy && rnd() % 5 == 0))
                sqlite3_bind_null(ws, 3);
            else
                sqlite3_bind_int64(ws, 3, 600000);
            sqlite3_bind_int64(ws, 4, 6000000);
            sqlite3_bind_int64(ws, 5, t);
            if (watched)
                sqlite3_bind_int64(ws, 6, t);
            else
                sqlite3_bind_null(ws, 6);
            sqlite3_step(ws);
            sqlite3_reset(ws);
        }
        if (!messy || rnd() % 8 != 0) {
            int64_t a = NOW_MS - (int64_t)(rnd() % (messy ? 45 : 900)) * DAY;
            sqlite3_bind_text(ma, 1, key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(ma, 2, a);
            sqlite3_step(ma);
            sqlite3_reset(ma);
        }
    }
    sqlite3_finalize(st);
    sqlite3_prepare_v2(db,
                       "INSERT INTO series (key, sonarr_id, tvdb_id, title, sort_title, alternate_titles, year, overview,"
                       " rating, monitored, poster_token, fanart_token, raw_json)"
                       " VALUES (?1, ?2, ?2, ?3, ?6, ?4, 2010, 'A series overview.', 8.1, 1, 'p', 'f', ?5)",
                       -1, &st, 0);
    sqlite3_prepare_v2(db,
                       "INSERT INTO episode (key, series_key, sonarr_id, season, number, title, air_date, air_ms,"
                       " runtime_min, overview, monitored, episode_file_id, raw_json)"
                       " VALUES (?1, ?2, ?3, ?4, ?5, ?8, '2025-01-10', ?9, 45, 'An episode overview.', 1, ?7, ?6)",
                       -1, &ep, 0);
    sqlite3_prepare_v2(db,
                       "INSERT OR REPLACE INTO episode_file (sonarr_id, series_key, path, size, date_added_ms, raw_json)"
                       " VALUES (?1, ?2, ?3, 1000, 5, ?4)",
                       -1, &ef, 0);
    for (int i = 0; i < NS; i++) {
        char key[32], title[96];
        snprintf(key, sizeof key, "tvdb:%d", i);
        if (messy && i % 6 == 0)
            snprintf(title, sizeof title, "Twin Series");
        else
            snprintf(title, sizeof title, "Some Series %d", i);
        sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 2, i);
        sqlite3_bind_text(st, 3, title, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 4, "[\"Alt Series\",\"Eine Serie\"]", -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 5, raw, 3500, SQLITE_STATIC);
        sqlite3_bind_text(st, 6, messy && i % 9 == 0 ? "some series" : title, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) != SQLITE_DONE) {
            fprintf(stderr, "ins series: %s\n", sqlite3_errmsg(db));
            exit(9);
        }
        sqlite3_reset(st);
        /* How far the Household is into it. */
        int watched_to = -1;
        int64_t act = 0;
        if (messy) {
            unsigned r = rnd() % 10;
            watched_to = r < 4 ? -1 : (int)(rnd() % (unsigned)(EPS + 1)) - 1;
            act = NOW_MS - (int64_t)(rnd() % 8) * 40 * DAY;
        } else if (i % 10 == 0) { /* 30 of 300: Next Up fills to its cap */
            watched_to = 5 + i % 20;
            act = NOW_MS - (int64_t)(i % 60) * DAY;
        }
        bool no_files = messy && rnd() % 12 == 0; /* a Series outside the Library */
        int eps = messy ? 1 + (int)(rnd() % (unsigned)EPS) : EPS;
        for (int e = 0; e < eps; e++) {
            char ek[48], path[200];
            snprintf(ek, sizeof ek, "tvdb:%d:ep:%d", i, e);
            int season = 1 + e / 10, number = 1 + e % 10;
            if (messy && e < 2 && i % 3 == 0)
                season = 0; /* specials */
            bool has_file = !no_files && (!messy || rnd() % 6 != 0);
            int file_id = i * 1000 + e;
            if (messy && e % 5 == 1 && has_file)
                file_id = i * 1000 + e - 1; /* shares the previous Episode's file (if that one has it) */
            sqlite3_bind_text(ep, 1, ek, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ep, 2, key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(ep, 3, i * 1000 + e);
            sqlite3_bind_int(ep, 4, season);
            sqlite3_bind_int(ep, 5, number);
            sqlite3_bind_text(ep, 6, raw, 800, SQLITE_STATIC);
            if (has_file)
                sqlite3_bind_int(ep, 7, file_id);
            else
                sqlite3_bind_null(ep, 7);
            if (messy && rnd() % 7 == 0)
                sqlite3_bind_null(ep, 8);
            else
                sqlite3_bind_text(ep, 8, "Ep Title", -1, SQLITE_STATIC);
            if (messy && rnd() % 9 == 0)
                sqlite3_bind_null(ep, 9);
            else
                sqlite3_bind_int64(ep, 9, NOW_MS - (int64_t)(messy ? (int)(rnd() % 40) - 5 : 400) * DAY);
            if (sqlite3_step(ep) != SQLITE_DONE) {
                fprintf(stderr, "ins ep: %s\n", sqlite3_errmsg(db));
                exit(9);
            }
            sqlite3_reset(ep);
            if (has_file) {
                snprintf(path, sizeof path, "/data/tv/Some Series %d/Season %02d/Some Series %d - S%02dE%02d - Title.mkv",
                         i, season, i, season, number);
                sqlite3_bind_int(ef, 1, file_id);
                sqlite3_bind_text(ef, 2, key, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ef, 3, path, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ef, 4, raw, 1500, SQLITE_STATIC);
                sqlite3_step(ef);
                sqlite3_reset(ef);
            }
            /* messy: now and then one Watched out of order, past where the
             * Household has got to (a later Episode Watched after a Resume Point). */
            bool watched = e <= watched_to || (messy && rnd() % 13 == 0);
            bool resume = messy ? rnd() % 15 == 0 : (i % 50 == 7 && e == 3);
            if (watched || resume) {
                int64_t t = messy ? NOW_MS - (int64_t)(rnd() % 5) * 30 * DAY : act;
                sqlite3_bind_text(ws, 1, ek, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(ws, 2, watched);
                if (resume)
                    sqlite3_bind_int64(ws, 3, 300000);
                else
                    sqlite3_bind_null(ws, 3);
                sqlite3_bind_int64(ws, 4, 2700000);
                sqlite3_bind_int64(ws, 5, t);
                if (watched)
                    sqlite3_bind_int64(ws, 6, t);
                else
                    sqlite3_bind_null(ws, 6);
                sqlite3_step(ws);
                sqlite3_reset(ws);
            }
            if (has_file && (!messy || rnd() % 10 != 0)) {
                int64_t a = NOW_MS - (int64_t)(rnd() % (messy ? 50 : 900)) * DAY;
                sqlite3_bind_text(ea, 1, ek, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ea, 2, a);
                sqlite3_step(ea);
                sqlite3_reset(ea);
            }
        }
        const char *follow = "automatic";
        if (messy) {
            unsigned r = rnd() % 10;
            follow = r == 0 ? "ignored" : r < 3 ? "following" : "automatic";
        }
        if (act || (messy && rnd() % 2)) {
            sqlite3_bind_text(ss, 1, key, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ss, 2, follow, -1, SQLITE_STATIC);
            if (act && !(messy && rnd() % 4 == 0))
                sqlite3_bind_int64(ss, 3, act);
            else
                sqlite3_bind_null(ss, 3);
            sqlite3_step(ss);
            sqlite3_reset(ss);
        }
    }
    sqlite3_finalize(st);
    sqlite3_finalize(ep);
    sqlite3_finalize(ef);
    sqlite3_finalize(ws);
    sqlite3_finalize(ma);
    sqlite3_finalize(ea);
    sqlite3_finalize(ss);
    ex(db, "COMMIT");
}
#endif
