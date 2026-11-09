/*
 * Radarr's Movies: GET /api/v3/movie in one call, parsed into Movie
 * records plus each Movie's raw JSON (so later features, such as track
 * languages from mediaInfo, need no new fetch).
 *
 * A Movie is identified by its outside id (bs_movie.key): "tmdb:<id>",
 * or "imdb:<id>" when Radarr has no tmdbId. Movies with neither are
 * skipped, because nothing could be remembered about them.
 */
#ifndef BS_RADARR_MOVIE_H
#define BS_RADARR_MOVIE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/config.h"
#include "core/ports.h"

typedef struct bs_movie {
    char *key;           /* outside id, see above */
    int64_t radarr_id;   /* Radarr's internal id: changes on re-add */
    int64_t tmdb_id;     /* 0 = none */
    char *imdb_id;       /* NULL = none */
    char *title;
    char *sort_title;     /* Radarr's sortTitle, or the title */
    char *original_title; /* NULL = none */
    char *alternate_titles_json; /* JSON array of strings, "[]" when none */
    int year;             /* 0 = unknown */
    char *overview;       /* NULL = none */
    int runtime_min;      /* 0 = unknown */
    double rating;        /* IMDb, else TMDB; < 0 = none */
    char *genres_json;    /* JSON array of strings */
    char *certification;  /* NULL = none */
    bool monitored;
    bool has_file;
    char *file_path;      /* as Radarr reports it (before Path Mapping) */
    int64_t file_size;
    int64_t file_date_added_ms; /* -1 = unknown */
    /* Image tokens (the lastWrite/h query value; "" when the URL has none),
     * NULL when Radarr has no such image. */
    char *poster_token;
    char *fanart_token;
    char *clearlogo_token;
    char *raw_json;
} bs_movie;

typedef struct bs_movie_list {
    bs_movie *items;
    size_t count;
    size_t cap;
} bs_movie_list;

void bs_movie_list_clear(bs_movie_list *list);

/* Parses a /movie response body. On failure returns false and sets *error
 * (free it); *out is left empty. */
bool bs_radarr_parse_movies(const char *json, size_t len, bs_movie_list *out, char **error);

/* GETs /api/v3/movie from the configured Radarr and parses it. On failure
 * returns false and sets *error to one sentence (free it). */
bool bs_radarr_fetch_movies(const bs_http_port *http, const bs_source_config *radarr, bs_movie_list *out,
                            char **error);

#endif
