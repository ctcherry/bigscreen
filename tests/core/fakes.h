/*
 * Fakes for the core's five ports (see src/core/ports.h). They are thin on
 * purpose: grow each one when a ticket first needs more from it, and keep
 * tests asserting on what the outside world would see (requests made,
 * commands received), never on core internals.
 */
#ifndef BS_TEST_FAKES_H
#define BS_TEST_FAKES_H

#include <stdbool.h>
#include <stddef.h>

#include "core/ports.h"
#include "core/util.h"

/* ---- Clock: manually advanced ------------------------------------------- */

typedef struct fake_clock {
    bs_clock_port port;
    int64_t monotonic_ms;
    int64_t wall_ms;
} fake_clock;

void fake_clock_init(fake_clock *clock);
void fake_clock_advance(fake_clock *clock, int64_t ms); /* moves both clocks */

/* ---- Filesystem (Media Share and local files): temp dirs plus injected errno */

typedef struct fake_fs_failure {
    char *path; /* the path itself, and everything under it */
    int error;
} fake_fs_failure;

typedef struct fake_fs {
    bs_fs_port port;
    const bs_fs_port *real;
    fake_fs_failure *failures;
    size_t failure_count;
} fake_fs;

void fake_fs_init(fake_fs *fs);
void fake_fs_free(fake_fs *fs);
/* Every call on `path` (or below it) now fails with `error`. */
void fake_fs_fail(fake_fs *fs, const char *path, int error);

/* ---- Catalog Source HTTP: canned responses by URL ----------------------- */

typedef struct fake_http_route {
    char *url; /* exact match, or a prefix when it ends in '*' */
    bs_http_outcome outcome;
    long status;
    char *body;
} fake_http_route;

typedef struct fake_http_call {
    char *url;
    char *api_key;
} fake_http_call;

typedef struct fake_http {
    bs_http_port port;
    fake_http_route *routes;
    size_t route_count;
    fake_http_call *calls;
    size_t call_count;
} fake_http;

void fake_http_init(fake_http *http);
void fake_http_free(fake_http *http);
void fake_http_respond(fake_http *http, const char *url, long status, const char *body);
void fake_http_fail(fake_http *http, const char *url, bs_http_outcome outcome);
/* Unrouted URLs answer 404. */

/* ---- Player: records commands, scripts events --------------------------- */

typedef struct fake_player {
    bs_player_port port;
    bs_ptr_list commands; /* char *, e.g. "load /x.mkv start=0 paused" */
} fake_player;

void fake_player_init(fake_player *player);
void fake_player_free(fake_player *player);
/* Events go to the core with bs_core_on_player_event(). */

/* ---- Display Mode Switcher: records requests --------------------------- */

typedef struct fake_display {
    bs_display_port port;
    bool can_switch;
    bs_display_mode current;
    bs_display_mode *requests;
    size_t request_count;
} fake_display;

void fake_display_init(fake_display *display);
void fake_display_free(fake_display *display);
/* Answers go to the core with bs_core_on_display_result(). */

/* ---- Canned Radarr /movie responses ------------------------------------- */

/* Radarr's /movie URL under test_minimal_config (harness.h). */
#define FAKE_RADARR_MOVIES_URL "http://radarr.test:7878/api/v3/movie"

typedef struct fake_movie {
    long long id;   /* Radarr id; 0 = position + 1 */
    long long tmdb; /* 0 = none */
    const char *imdb;
    const char *title;
    const char *sort_title; /* NULL = lower-cased title */
    int year;
    const char *file;       /* movieFile.path; NULL = no file */
    const char *date_added; /* movieFile.dateAdded (ISO 8601) */
    long long size;
} fake_movie;

/* A Radarr-shaped JSON array (title strings are not escaped). */
char *fake_radarr_movies_json(const fake_movie *movies, size_t count);
/* Answers FAKE_RADARR_MOVIES_URL with that array (replacing earlier answers). */
void fake_radarr_serve_movies(fake_http *http, const fake_movie *movies, size_t count);

#endif
