/*
 * Library Rules: pure queries over the Catalog Store and the State Store
 * (one connection: catalog.db with state.db attached) and, where a rule
 * needs it, the time passed in. Nothing here writes or reads the Clock.
 *
 * So far: Library membership and the Movies in the Library. Home rows,
 * the Series page main button and Watch State transitions join here.
 */
#ifndef BS_LIBRARY_H
#define BS_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sqlite3.h>

/* A Movie as the browsing screens show it. */
typedef struct bs_library_movie {
    char *key;    /* outside id */
    char *title;
    int year;     /* 0 = unknown */
    int64_t radarr_id;
    char *poster; /* image handle (core/artwork.h): Radarr's poster, else a generated title card */
    char *fanart;    /* NULL = none */
    char *clearlogo; /* NULL = none */
} bs_library_movie;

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

#endif
