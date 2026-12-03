/*
 * state.db schema, as an append-only list. state.db is precious (Watch
 * State, Follow State, Arrival, track choices, preferences) and must
 * survive losing the cache. Append new migrations at the end with the next
 * version; never edit one that has shipped.
 */
#include "core/store/db.h"

const bs_migration bs_state_migrations[] = {
    {1, "initial",
     "CREATE TABLE store_info (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
     "INSERT INTO store_info (key, value) VALUES ('store', 'state')"},
    /* Arrival per Movie, keyed by outside id ('tmdb:603', else 'imdb:tt..').
     * Rows outlive the Movie's removal from Radarr. Times are Unix epoch ms
     * (wall clock). */
    {2, "movie arrival",
     "CREATE TABLE movie_arrival ("
     "  key TEXT PRIMARY KEY,"
     "  has_file INTEGER NOT NULL,"         /* as last seen */
     "  arrival_ms INTEGER,"                /* NULL until first seen with a file */
     "  last_seen_without_file_ms INTEGER"  /* NULL if never seen without one */
     ")"},
    /* Watch State per Movie (and, from ticket 08, per Episode), keyed by
     * outside id. A row exists once anything was recorded; no row means
     * unwatched with no Resume Point. Times are ms: positions from the start
     * of the file, timestamps Unix epoch (wall clock). */
    {3, "watch state",
     "CREATE TABLE watch_state ("
     "  key TEXT PRIMARY KEY,"
     "  watched INTEGER NOT NULL DEFAULT 0,"
     "  resume_ms INTEGER,"      /* the Resume Point; NULL = none */
     "  duration_ms INTEGER,"    /* as playback last measured it; NULL = unknown */
     "  last_played_ms INTEGER," /* when playback last stopped; NULL = never */
     "  watched_at_ms INTEGER"   /* when it became Watched; NULL = not Watched */
     ")"},
    /* Arrival per Episode, as movie_arrival is per Movie, keyed by the
     * Episode's outside id ('tvdb:81189:ep:349232', else 'tvdb:81189:s01e02').
     * Follow State and the last watch activity per Series ('tvdb:81189'):
     * no row means Automatic with no activity recorded. */
    {4, "episode arrival and series state",
     "CREATE TABLE episode_arrival ("
     "  key TEXT PRIMARY KEY,"
     "  has_file INTEGER NOT NULL,"
     "  arrival_ms INTEGER,"
     "  last_seen_without_file_ms INTEGER"
     ");"
     "CREATE TABLE series_state ("
     "  key TEXT PRIMARY KEY,"
     "  follow_state TEXT NOT NULL DEFAULT 'automatic'" /* or 'following', 'ignored' */
     "    CHECK (follow_state IN ('automatic', 'following', 'ignored')),"
     "  last_activity_ms INTEGER"            /* NULL = none recorded */
     ")"},
    /* The Movies and Series grids' sort and Unwatched filter, one row per
     * grid ('movies', 'series'): sort is 'az', 'recent', 'year' or 'rating'. */
    {5, "grid preferences",
     "CREATE TABLE grid_prefs ("
     "  grid TEXT PRIMARY KEY,"
     "  sort TEXT NOT NULL,"
     "  unwatched_only INTEGER NOT NULL"
     ")"},
    /* Remembered track choices per Movie ('tmdb:603') and per Series
     * ('tvdb:81189', all its Episodes), as language + kind, never a track
     * index (ticket 13). Audio and subtitles are remembered separately; a
     * NULL column means nothing remembered for it. sub_kind 'off' is a
     * remembered "no subtitles". */
    {6, "track choices",
     "CREATE TABLE track_choice ("
     "  key TEXT PRIMARY KEY,"
     "  audio_lang TEXT,"
     "  sub_lang TEXT,"
     "  sub_kind TEXT CHECK (sub_kind IN ('full', 'sdh', 'forced', 'off'))"
     ")"},
    /* Tickets 50 and 53: from here on a track_choice column holds only the
     * Household's explicit pick for that kind (NULL is "Auto"). The
     * subtitles of rows from before go back to Auto (ticket 53: The Empire
     * Strikes Back kept coming back with subtitles the Household had turned
     * off); the audio, only ever written by an audio pick, stays. Rows left
     * with nothing are dropped. No other table is touched. */
    {7, "track choices: explicit picks only",
     "UPDATE track_choice SET sub_lang = NULL, sub_kind = NULL;"
     "DELETE FROM track_choice WHERE audio_lang IS NULL"},
    /* HDR output (ADR 0014): the Playback Overlay's HDR choice per Movie
     * ('tmdb:603') and per Series ('tvdb:81189'), as track choices are.
     * Only "off" is kept: a row means the title goes out as SDR; turning
     * HDR back on deletes it. */
    {8, "hdr choices",
     "CREATE TABLE hdr_choice ("
     "  key TEXT PRIMARY KEY"
     ")"},
};

const size_t bs_state_migration_count = sizeof bs_state_migrations / sizeof bs_state_migrations[0];
