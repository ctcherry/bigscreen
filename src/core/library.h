/*
 * Library Rules: pure queries over the Catalog Store and the State Store
 * (one connection: catalog.db with state.db attached) and, where a rule
 * needs it, the time passed in. Nothing here writes or reads the Clock.
 *
 * So far: Library membership, the Movies and Series in the Library, one
 * Movie's or Series' page details, a Series' Episodes with their status,
 * Next Up, reading Watch State and Follow State. Home rows join here.
 * (Manual marks are written by store/state.c.)
 */
#ifndef BS_LIBRARY_H
#define BS_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sqlite3.h>

#include "core/config.h"
#include "core/media_facts.h"
#include "core/screen_model.h"
#include "core/util.h"

/* Watch State as the screens show it (no row in state.db = all zero). */
typedef struct bs_watch_state {
    bool watched;
    int64_t resume_ms;   /* the Resume Point; 0 = none */
    int64_t duration_ms; /* as playback measured it; 0 = unknown */
} bs_watch_state;

/* The Resume Point as a fraction of the duration (else of `runtime_min`),
 * 0 when there's none or no length is known; at most 1. */
double bs_watch_progress(const bs_watch_state *ws, int runtime_min);

/* ---- Grid sort and filter (Movies and Series grids) --------------------------- */

/* How a grid is sorted. Every order breaks ties A–Z, so it is stable:
 *   A–Z            by sort title ("The Abyss" under A);
 *   Recently Added newest Arrival first (a Series: its newest Episode
 *                  Arrival); never-arrived last;
 *   Year           newest first, unknown years last;
 *   Rating         highest first, unrated last. */
typedef enum bs_grid_sort {
    BS_SORT_AZ,
    BS_SORT_RECENT,
    BS_SORT_YEAR,
    BS_SORT_RATING,
    BS_SORT_COUNT
} bs_grid_sort;

/* What the Household chose for one grid: the sort, and whether to show only
 * Unwatched Titles (a Movie not Watched; a Series that is not fully
 * Watched, by the same rule as its poster's tick). */
typedef struct bs_grid_prefs {
    bs_grid_sort sort;
    bool unwatched_only;
} bs_grid_prefs;

const char *bs_grid_sort_label(bs_grid_sort sort); /* "A–Z", "Recently Added", "Year", "Rating" */
const char *bs_grid_sort_id(bs_grid_sort sort);    /* what state.db stores */
/* The remembered prefs of "movies" or "series"; A–Z and unfiltered when
 * nothing (or nothing readable) is stored. */
bs_grid_prefs bs_library_grid_prefs(sqlite3 *db, const char *grid);

/* The letter a Title is filed under on the letter strip: its sort title's
 * first character if A–Z (any case), else '#'. */
char bs_library_letter_of(const char *sort_title);

/* A Movie as the browsing screens show it. */
typedef struct bs_library_movie {
    char *key;    /* outside id */
    char *title;
    int year;     /* 0 = unknown */
    int64_t radarr_id;
    char *poster; /* image handle (core/artwork.h): Radarr's poster, else a generated title card */
    char *fanart;    /* NULL = none */
    char *clearlogo; /* NULL = none */
    int runtime_min; /* 0 = unknown */
    bs_watch_state watch;
    char letter;     /* 'A'..'Z' or '#': its place on the grid's letter strip */
} bs_library_movie;

/* What a Movie page adds to that. */
typedef struct bs_library_movie_details {
    char *overview;      /* NULL = none */
    double rating;       /* < 0 = none */
    char *certification; /* NULL = none */
} bs_library_movie_details;

void bs_library_movie_free(bs_library_movie *movie);
void bs_library_movie_details_clear(bs_library_movie_details *details);

typedef struct bs_library_movies {
    bs_library_movie *items;
    size_t count;
} bs_library_movies;

void bs_library_movies_clear(bs_library_movies *movies);

/* Every Movie in the Library (it has a file), A–Z by sort title. Returns
 * false (and an empty list) if the query failed. */
bool bs_library_movies_az(sqlite3 *db, bs_library_movies *out);
/* Whether any Movie is in the Library (ticket 17's first launch). */
bool bs_library_has_movies(sqlite3 *db);
/* The same, sorted and filtered as a grid shows them (ticket 19). */
bool bs_library_movies_query(sqlite3 *db, bs_grid_prefs prefs, bs_library_movies *out);
/* Every Movie in the catalog, with or without a file (for keeping art while
 * a Title is still known to Radarr). Same shape and order. */
bool bs_catalog_movies_az(sqlite3 *db, bs_library_movies *out);

/* The file a Library Movie plays (as Radarr reports it, before Path
 * Mapping) and its title. False when the Movie isn't in the Library. */
bool bs_library_movie_file(sqlite3 *db, const char *key, char **path, char **title);
/* "S1·E3 · Title" (or "S1·E3"), the Menu heading for an Episode; NULL if
 * unknown. Free it. */
char *bs_library_episode_heading(sqlite3 *db, const char *key);
/* One Movie in the Library by outside id, with its page details. Returns
 * false (both zeroed) when it isn't in the Library (or the query failed). */
bool bs_library_movie_get(sqlite3 *db, const char *key, bs_library_movie *movie, bs_library_movie_details *details);

/* The Watch State of a Movie or Episode by outside id. */
bs_watch_state bs_library_watch_state(sqlite3 *db, const char *key);

/* ---- Series and Episodes --------------------------------------------------- */

/* Follow State (glossary): Automatic unless the Household chose otherwise
 * (setting it is ticket 16). */
typedef enum bs_follow_state {
    BS_FOLLOW_AUTOMATIC,
    BS_FOLLOW_FOLLOWING,
    BS_FOLLOW_IGNORED,
} bs_follow_state;

/* A Series as the browsing screens show it. A Series is in the Library
 * when at least one of its Episodes has a file. */
typedef struct bs_library_series {
    char *key;    /* "tvdb:<id>" */
    char *title;
    int year;     /* 0 = unknown */
    int64_t sonarr_id;
    char *poster; /* image handle: Sonarr's poster, else a generated title card */
    char *fanart;    /* NULL = none */
    char *clearlogo; /* NULL = none */
    /* Every regular Episode (Season 1 on) that has a file is Watched. */
    bool watched;
    char letter;     /* 'A'..'Z' or '#' */
} bs_library_series;

/* What a Series page adds to that. */
typedef struct bs_library_series_details {
    char *overview;      /* NULL = none */
    double rating;       /* Sonarr's; < 0 = none */
    char *certification; /* NULL = none */
    int season_count;    /* regular Seasons with at least one Episode */
    bs_follow_state follow;
} bs_library_series_details;

typedef struct bs_library_series_list {
    bs_library_series *items;
    size_t count;
} bs_library_series_list;

void bs_library_series_free(bs_library_series *series);
void bs_library_series_details_clear(bs_library_series_details *details);
void bs_library_series_list_clear(bs_library_series_list *list);

/* Every Series in the Library, A–Z by sort title. Returns false (and an
 * empty list) if the query failed. */
bool bs_library_series_az(sqlite3 *db, bs_library_series_list *out);
/* The same, sorted and filtered as the Series grid shows them. */
bool bs_library_series_query(sqlite3 *db, bs_grid_prefs prefs, bs_library_series_list *out);
/* Every Series in the catalog, in the Library or not (for keeping art
 * while Sonarr still knows the Series). Same shape and order. */
bool bs_catalog_series_az(sqlite3 *db, bs_library_series_list *out);
/* One Series in the Library by outside id, with its page details. Returns
 * false (both zeroed) when it isn't in the Library. */
bool bs_library_series_get(sqlite3 *db, const char *key, bs_library_series *series,
                           bs_library_series_details *details);
/* bs_library_series_get without the Watched tick, the Season count and the
 * Follow State (three subqueries per Series), for Home's cards:
 * series->watched is false, details->season_count 0 and details->follow
 * Automatic. */
bool bs_library_series_brief(sqlite3 *db, const char *key, bs_library_series *series,
                             bs_library_series_details *details);

/* A Title as the catalog has it, with nothing worked out. */
typedef struct bs_library_title {
    char *key;
    char *title;
    int year;               /* 0 = unknown */
    int64_t source_id;      /* Radarr's or Sonarr's id */
    char *poster;           /* image handles, as bs_library_movie's: never NULL */
    char *fanart;           /* NULL = none */
    char *clearlogo;
    char *sort_title;
    char *alternate_titles; /* a JSON array of strings, as stored */
    char *original_title;   /* Movies; NULL = none */
} bs_library_title;

typedef struct bs_library_titles {
    bs_library_title *items;
    size_t count;
} bs_library_titles;

void bs_library_titles_clear(bs_library_titles *titles);
/* Up to `max` Titles of `kind` (BS_SUBJECT_MOVIE or BS_SUBJECT_SERIES) whose
 * key sorts after `after_key` ("" = from the start), in key order.
 * `library_only` leaves out Titles with nothing to play. */
bool bs_library_titles_page(sqlite3 *db, bs_subject_kind kind, bool library_only, const char *after_key,
                            int max, bs_library_titles *out);
/* All of them, A-Z as bs_library_movies_az / bs_library_series_az order them. */
bool bs_library_titles_az(sqlite3 *db, bs_subject_kind kind, bool library_only, bs_library_titles *out);

/* An Episode as the Series page sees it at a given time. */
typedef enum bs_episode_status {
    BS_EPISODE_PLAYABLE, /* it has a file */
    BS_EPISODE_MISSING,  /* aired (airDateUtc has passed), no file */
    BS_EPISODE_UNAIRED,  /* no file, and not aired yet or no air date known */
} bs_episode_status;

typedef struct bs_library_episode {
    char *key;
    int season; /* 0 = specials */
    int number;
    char *title;    /* NULL = none */
    char *air_date; /* "2025-01-10"; NULL = unknown */
    int64_t air_ms; /* -1 = unknown */
    int runtime_min; /* 0 = unknown */
    int64_t file_id; /* 0 = no file; Episodes with the same id share one multi-episode file */
    bs_episode_status status;
    bs_watch_state watch;
} bs_library_episode;

typedef struct bs_library_episodes {
    bs_library_episode *items;
    size_t count;
} bs_library_episodes;

void bs_library_episodes_clear(bs_library_episodes *episodes);

/* Every Episode of a Series, by Season then episode number (Season 0
 * first, as numbered), with its status at wall time `now_ms`. */
bool bs_library_series_episodes(sqlite3 *db, const char *series_key, int64_t now_ms, bs_library_episodes *out);

/* What only the Series page shows of each Episode (Media Facts): its
 * overview and its file's facts. Kept out of bs_library_episode so Home,
 * which lists every Series' Episodes, doesn't read the files' JSON. */
typedef struct bs_library_episode_extra {
    char *overview;       /* NULL = none */
    bs_media_facts media; /* all zero without a file */
} bs_library_episode_extra;

/* One extra per Episode of `eps` (bs_library_series_episodes' list for
 * `series_key`), in its order; *out is NULL when the query fails or the
 * Episodes changed between the two queries. Free with
 * bs_library_episode_extras_free(*out, eps->count). */
void bs_library_series_episode_extras(sqlite3 *db, const char *series_key, const bs_library_episodes *eps,
                                      bs_library_episode_extra **out);
void bs_library_episode_extras_free(bs_library_episode_extra *extras, size_t count);

/* A Movie's Media Facts, from its file's; false (all zero) for a Movie
 * with no file or not in the Library. */
bool bs_library_movie_media(sqlite3 *db, const char *key, bs_media_facts *out);
/* The earliest wall time after `now_ms` at which one of these Episodes'
 * status changes with only time passing (an Unaired Episode's air time,
 * when it turns Missing); -1 = none (Codex KS01). */
int64_t bs_library_episodes_next_status_change(const bs_library_episodes *episodes, int64_t now_ms);

/* Next Up (wayfinder 04), over one Series' Episodes in that order: the
 * index of the first regular Episode after the furthest-along Watched one
 * (the highest Season and episode number). It never skips ahead: an
 * Episode without a file is still the answer. Season 0 is ignored
 * entirely. With nothing Watched it is the first regular Episode (S1·E1).
 * -1 when the furthest-along Watched Episode is the last regular one, or
 * there are no regular Episodes. Pure; Home's Next Up row (15) uses it. */
int bs_next_up_index(const bs_library_episode *episodes, size_t count);

/* The outside ids (char *, owned) of every Episode on the same file as
 * `key`, itself included, in episode order; just `key` when it has no file
 * (or isn't known). */
void bs_library_episode_file_keys(sqlite3 *db, const char *key, bs_ptr_list *out);

/* The file an Episode plays (ticket 14): its episode_file path as Sonarr
 * reports it, before Path Mapping. False (NULL) when it has no file. A
 * multi-episode file is the same path for every Episode on it. */
bool bs_library_episode_file(sqlite3 *db, const char *key, char **path);

/* The frame rate Radarr or Sonarr measured for a Movie's or an Episode's
 * file (mediaInfo.videoFps in the raw JSON), so the display can switch
 * before mpv has opened it. 0 when unknown. */
double bs_library_file_fps(sqlite3 *db, bool episode, const char *key);

/* HDR output's ticket 03: whether Radarr's or Sonarr's
 * mediaInfo.videoDynamicRangeType names an HDR file, so the display's HDR
 * can go on with the early switch. 1 HDR ("HDR10", "HDR10Plus", "PQ",
 * "HLG", "DV HDR10", ...), 0 SDR ("" or "DV SDR"), -1 unknown (NULL, or
 * "DV" alone: Dolby Vision with no HDR10 base layer; mpv's first frame
 * decides). */
int bs_library_dynamic_range_hdr(const char *type);
int bs_library_file_hdr(sqlite3 *db, bool episode, const char *key);

/* The Series an Episode key belongs to ("tvdb:81189:ep:349232" ->
 * "tvdb:81189"), malloc'd; NULL if it isn't an Episode key. */
char *bs_library_series_key_of(const char *episode_key);

/* The key an Episode is known by now, malloc'd, when `key` is a fallback
 * key ("tvdb:81189:s01e02") the catalog no longer has because the Episode
 * got its tvdbId since ("tvdb:81189:ep:349232", Codex KD-02); else NULL. */
char *bs_library_episode_key_now(sqlite3 *db, const char *key);

bs_follow_state bs_library_follow_state(sqlite3 *db, const char *series_key);

/* ---- What Home's rules read (home_rules.h) ----------------------------------- */

/* When things happened to a Movie or Episode (state.db). */
typedef struct bs_library_times {
    int64_t last_played_ms; /* playback last stopped (the Resume Point's time); 0 = never */
    int64_t watched_at_ms;  /* became Watched; 0 = not Watched */
    int64_t arrival_ms;     /* Arrival; -1 = none recorded */
} bs_library_times;

typedef struct bs_library_movie_activity {
    char *key;
    bs_watch_state watch;
    bs_library_times times;
} bs_library_movie_activity;

typedef struct bs_library_series_activity {
    char *key;
    bs_follow_state follow;
    int64_t last_activity_ms;     /* series_state's; 0 = none */
    bs_library_episodes episodes; /* as bs_library_series_episodes lists them; air_date is not read */
    bs_library_times *times;      /* one per Episode, same index */
} bs_library_series_activity;

/* Every Library Movie and Series with what Home's rules read, A–Z as
 * bs_library_movies_az and bs_library_series_az order them, from three
 * statements (Movies, Series, and every Episode in one pass). Episode
 * status is at wall time `now_ms`. Returns false (and everything empty)
 * if a query failed. */
typedef struct bs_library_activity {
    bs_library_movie_activity *movies;
    size_t movie_count;
    bs_library_series_activity *series;
    size_t series_count;
} bs_library_activity;

bool bs_library_activity_load(sqlite3 *db, int64_t now_ms, bs_library_activity *out);
void bs_library_activity_clear(bs_library_activity *activity);

/* ---- Files and Unplayable (ticket 21) --------------------------------------- */

/* The file a Library Movie or Episode plays, as the catalog has it now. */
typedef struct bs_library_file {
    char *source_path;     /* as the Catalog Source reports it (before Path Mapping) */
    int64_t size;          /* -1 = unknown */
    int64_t date_added_ms; /* -1 = unknown */
    bs_source_scope source; /* BS_SOURCE_RADARR for a Movie, BS_SOURCE_SONARR for an Episode */
    char *title;           /* the Movie's title, or the Series' for an Episode */
} bs_library_file;

/* False (and `out` zeroed) when it isn't in the Library or has no file. */
bool bs_library_file_of(sqlite3 *db, bs_subject_kind kind, const char *key, bs_library_file *out);
void bs_library_file_clear(bs_library_file *file);

/* Whether a Movie or Episode is known to be Unplayable: there is a mark
 * naming it (or, for an Episode, another Episode of the Series on the same
 * file) with the source path, size and dateAdded the catalog has now (so
 * an upgraded file starts clean). When `reason` is not NULL it gets the
 * reason's sentence (core/failure.h; malloc'd) or NULL. The marks are read
 * into a per-connection cache, again only after a mark was set or cleared,
 * a sync pruned some or changed a Series' Episodes
 * (bs_catalog_unplayable_writes), so asking for every card is cheap. A
 * read that failed counts as no marks and is tried again after the next
 * write of any kind on the connection. */
bool bs_library_unplayable(sqlite3 *db, bs_subject_kind kind, const char *key, char **reason);
/* For tests: how many times the marks were read on this connection. */
size_t bs_library_unplayable_refreshes(sqlite3 *db);

#endif
