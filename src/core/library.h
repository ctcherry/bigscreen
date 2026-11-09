/*
 * Library Rules: pure queries over the Catalog Store and the State Store
 * (one connection: catalog.db with state.db attached) and, where a rule
 * needs it, the time passed in. Nothing here writes or reads the Clock.
 *
 * So far: Library membership, the Movies in the Library, one Movie's page
 * details, and reading Watch State. Home rows and the Series page main
 * button join here. (Manual marks are written by store/state.c.)
 */
#ifndef BS_LIBRARY_H
#define BS_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sqlite3.h>

/* Watch State as the screens show it (no row in state.db = all zero). */
typedef struct bs_watch_state {
    bool watched;
    int64_t resume_ms;   /* the Resume Point; 0 = none */
    int64_t duration_ms; /* as playback measured it; 0 = unknown */
} bs_watch_state;

/* The Resume Point as a fraction of the duration (else of `runtime_min`),
 * 0 when there's none or no length is known; at most 1. */
double bs_watch_progress(const bs_watch_state *ws, int runtime_min);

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
/* Every Movie in the catalog, with or without a file (for keeping art while
 * a Title is still known to Radarr). Same shape and order. */
bool bs_catalog_movies_az(sqlite3 *db, bs_library_movies *out);

/* One Movie in the Library by outside id, with its page details. Returns
 * false (both zeroed) when it isn't in the Library (or the query failed). */
bool bs_library_movie_get(sqlite3 *db, const char *key, bs_library_movie *movie, bs_library_movie_details *details);

/* The Watch State of a Movie or Episode by outside id. */
bs_watch_state bs_library_watch_state(sqlite3 *db, const char *key);

#endif
