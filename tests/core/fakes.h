/*
 * Fakes for the core's six ports (see src/core/ports.h). They are thin on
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

typedef struct fake_fs_held {
    uint64_t id;
    bs_fs_probe_result result;
    char *path;       /* a hung probe: classified as the paths stand at release */
    char *share_root; /* its share root (may be NULL) */
} fake_fs_held;

typedef struct fake_fs {
    bs_fs_port port;
    const bs_fs_port *real;
    fake_fs_failure *failures;
    size_t failure_count;
    /* Asynchronous probe_start: classified (bs_fs_probe_classify, over this
     * fake's own members) when asked, and by default the answer goes to
     * *core inside probe_start itself. With `hold` set, answers wait until
     * fake_fs_release. `probes` lists every path asked, in order. */
    struct bs_core **core; /* set by the harness */
    bool hold;
    fake_fs_held *held;
    size_t held_count;
    char **probes;
    size_t probe_count;
    /* Hung paths (ticket 21; a stuck CIFS mount): probes on them or below
     * get no answer until fake_fs_release, which answers as the path
     * stands then (fake_fs_fail it first for an EIO after the hang). */
    char **hung;
    size_t hung_count;
    /* The Media Share's roots (fake_fs_share). share_sync_calls counts every
     * stat, read_file, probe_readable and list_subdirs at or below one of
     * them, or at or below a hung path, made outside a probe: the window's
     * core must make none (ADR 0008). classify_followups counts the stat
     * and list_subdirs calls made inside a probe. */
    char **shares;
    size_t share_count;
    size_t share_sync_calls;
    size_t classify_followups;
    bool in_probe; /* inside the fake's own bs_fs_probe_classify */
    /* Set by fake_fs_windows: drive and UNC paths live under this folder. */
    char *windows_root;
    /* fake_fs_readable_by_others: stat says others_can_read for these. */
    char **readable;
    size_t readable_count;
} fake_fs;

void fake_fs_init(fake_fs *fs);
void fake_fs_free(fake_fs *fs);
/* Delivers every held probe answer to the core, oldest first; returns how many. */
size_t fake_fs_release(fake_fs *fs);
/* Every call on `path` (or below it) now fails with `error`. */
void fake_fs_fail(fake_fs *fs, const char *path, int error);
/* What the fake's probe thread decides for `path` (bs_fs_probe_classify
 * over this fake, counted as inside a probe), as the paths stand now. */
bs_fs_probe_result fake_fs_classify(fake_fs *fs, const char *path, const char *share_root);
/* `root` (and everything under it) is on the Media Share: see share_sync_calls. */
void fake_fs_share(fake_fs *fs, const char *root);
/* Probes on `path` (or below it) now hang until fake_fs_release. */
void fake_fs_hang(fake_fs *fs, const char *path);
/* No path hangs any more (held probes still wait for fake_fs_release). */
void fake_fs_unhang(fake_fs *fs);
/* stat on exactly `path` now reports others_can_read, whatever the real
 * file's permissions (a group-readable mode, or a DACL granting Users). */
void fake_fs_readable_by_others(fake_fs *fs, const char *path);
/* Pretends to be a Windows host: path_style becomes windows, and "C:/x"
 * is <dir>/C/x and "//server/share/x" is <dir>/UNC/server/share/x on the
 * real disk. Other paths are used as they are. */
void fake_fs_windows(fake_fs *fs, const char *dir);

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

typedef struct fake_http_held {
    uint64_t id;
    char *url;
    bs_http_response response;
} fake_http_held;

typedef struct bs_core bs_core;

typedef struct fake_http {
    bs_http_port port;
    fake_http_route *routes;
    size_t route_count;
    fake_http_call *calls;
    size_t call_count;
    /* Asynchronous `start`: by default the answer goes to *core inside
     * start itself. With `hold` set, answers wait (as the routes stood when
     * the request started) until fake_http_release. */
    bs_core **core; /* set by the harness */
    bool hold;
    fake_http_held *held;
    size_t held_count;
} fake_http;

void fake_http_init(fake_http *http);
void fake_http_free(fake_http *http);
void fake_http_respond(fake_http *http, const char *url, long status, const char *body);
void fake_http_fail(fake_http *http, const char *url, bs_http_outcome outcome);
/* Unrouted URLs answer 404. */
/* Delivers every held answer to the core, oldest first; returns how many. */
size_t fake_http_release(fake_http *http);
/* Delivers only the oldest held answer whose URL starts with `prefix`;
 * returns whether there was one. */
bool fake_http_release_one(fake_http *http, const char *prefix);
/* How many requests (calls / held answers) have a URL starting with `prefix`. */
size_t fake_http_calls_to(const fake_http *http, const char *prefix);
size_t fake_http_held_to(const fake_http *http, const char *prefix);

/* ---- Player: records commands, scripts events --------------------------- */

typedef struct fake_player {
    bs_player_port port;
    /* char *, in call order:
     *   "load <path> start=<seconds>[ paused][ options=<n>]"
     *   "pause yes|no", "seek <s> exact|keyframe", "aid <id>", "sid <id>|no",
     *   "stop", "display-fps-override <fps>", "release audio", "hdr on|off",
 *   "stats";
     * a load whose hdr_allowed is false ends " hdr-off" */
    bs_ptr_list commands;
    int load_result; /* what load returns; 0 by default */
    int cache_mb;    /* the last load's cache_mb; -1 before any load */
    uint64_t last_load_id; /* the last load's id; 0 before any load */
    /* When set (and shared with a fake_display's `order`), each command is
     * also pushed here as "player <command>", so a test sees the order of
     * the Player's and the Display's calls together (ticket 260). */
    bs_ptr_list *order;
} fake_player;

void fake_player_init(fake_player *player);
void fake_player_free(fake_player *player);
/* How many recorded commands start with `prefix`. */
size_t fake_player_count(const fake_player *player, const char *prefix);
/* The last command starting with `prefix`, or NULL. */
const char *fake_player_last(const fake_player *player, const char *prefix);
/* Events go to the core with bs_core_on_player_event() (scripted by the
 * test, as mpv would send them). */
/* A release_audio for tests to set on the port (ticket 52c; NULL by
 * default): records "release audio"; the test answers with
 * BS_PLAYER_AUDIO_RELEASED. */
void fake_player_release_audio(void *self);
/* A request_stats for tests to set on the port (the Info Panel; NULL by
 * default, so there is no Info button): records "stats"; the test answers
 * with BS_PLAYER_STATS. */
void fake_player_request_stats(void *self);

/* ---- Display Mode Switcher: records requests, answers when told --------- */

typedef struct fake_display {
    bs_display_port port;
    bool can_switch;         /* false: current_mode and every request say no */
    bool refuse;             /* request_mode/restore_mode return false (nothing asked) */
    /* PB-8: rates the Display has no mode at: request_mode returns false
     * for them, as the adapter does, and records "refused switch <mode>". */
    double no_mode_hz[4];
    size_t no_mode_count;
    bs_display_mode current; /* 3840x2160@60 by default */
    /* char *, in call order: "switch <w>x<h>@<hz>" and "restore <w>x<h>@<hz>",
     * hz printed with %g (23.976 as 23.976), then " hdr on|off" when the
     * request sets HDR (ticket 03; `current.hdr`/`hdr_capable` say the
     * Display's, KEEP and false by default). */
    bs_ptr_list calls;
    bs_display_mode last;    /* the mode last asked for */
    size_t unanswered;       /* asked, not yet answered */
    /* Display loss (ticket 17). Calls also record "forget" (which, as the
     * adapter does, drops the request in flight: its answer never comes) and
     * "backstop restore <w>x<h>@<hz>" / "backstop already" / "backstop none". */
    const char *name;        /* "HDMI-A-1" */
    bool gone;               /* current_mode and every request say no */
    bool marker;             /* the marker, kept as the adapter keeps it */
    bs_display_mode marker_mode;
    bool last_restore, last_wrote; /* the last request: a restore; it wrote the marker */
    bs_ptr_list *order;      /* when set, each call is also pushed here as "display <call>" */
} fake_display;

void fake_display_init(fake_display *display);
void fake_display_free(fake_display *display);
/* How many recorded calls start with `prefix`. */
size_t fake_display_count(const fake_display *display, const char *prefix);
/* The last recorded call, or NULL. */
const char *fake_display_last(const fake_display *display);
/* Answers the oldest unanswered request as the compositor would: on
 * applied the display is now at the mode asked for. Goes to the core with
 * bs_core_on_display_result(). */
void fake_display_answer(fake_display *display, bs_core *core, bool applied);
/* The Display goes away / comes back (at `mode`, the mode it comes back
 * at; NULL = as it was), told to the core by name. */
void fake_display_gone(fake_display *display, bs_core *core);
void fake_display_back(fake_display *display, bs_core *core, const bs_display_mode *mode);
/* The mode changed under us (ticket 241): the Display is now at `mode`,
 * and the core is told as the adapter tells it. */
void fake_display_mode_changed(fake_display *display, bs_core *core, const bs_display_mode *mode);

/* ---- Artwork Pipeline: records what the core asks for ------------------ */

typedef struct fake_artwork {
    bs_artwork_port port;
    /* char *, in call order:
     *   "request <role> <handle> <url> key=<api key>[ backdrop]"
     *   "request title <handle> \"<title>\" <year>[ backdrop]"
     *   "forget <handle>"
     *   "paused yes|no"
     * where role is poster, fanart or clearlogo. */
    bs_ptr_list calls;
    /* keep_only: how many calls (kept across fake_artwork_reset), and the
     * last call's handles (char *). */
    size_t keep_calls;
    bs_ptr_list kept;
} fake_artwork;

void fake_artwork_init(fake_artwork *artwork);
void fake_artwork_free(fake_artwork *artwork);
/* Forgets the calls recorded so far. */
void fake_artwork_reset(fake_artwork *artwork);
/* How many recorded calls start with `prefix`. */
size_t fake_artwork_count(const fake_artwork *artwork, const char *prefix);
/* Is there a call exactly equal to `call`? */
bool fake_artwork_has(const fake_artwork *artwork, const char *call);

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
    /* Image tokens (lastWrite=<token>). poster: NULL = "1"; no_poster drops
     * it. fanart, clearlogo: NULL = none. */
    const char *poster;
    bool no_poster;
    const char *fanart;
    const char *clearlogo;
    /* Other names (ticket 18): Radarr's originalTitle, and a NULL-terminated
     * list of alternateTitles. */
    const char *original_title;
    const char *const *alternates;
    double rating; /* IMDb rating; 0 = none */
    double fps;    /* movieFile.mediaInfo.videoFps; 0 = no mediaInfo */
    const char *dynamic_range; /* mediaInfo.videoDynamicRangeType (with fps); NULL = none */
    const char *media_info;    /* movieFile.mediaInfo as a JSON object, in place of fps's; NULL = none */
} fake_movie;

/* A Radarr-shaped JSON array (title strings are not escaped). */
char *fake_radarr_movies_json(const fake_movie *movies, size_t count);
/* Answers FAKE_RADARR_MOVIES_URL with that array (replacing earlier answers). */
void fake_radarr_serve_movies(fake_http *http, const fake_movie *movies, size_t count);

/* ---- Canned Sonarr /series and /episode responses ------------------------ */

/* Sonarr's URLs under test_minimal_config (harness.h). */
#define FAKE_SONARR_URL "http://sonarr.test:8989/api/v3/"
#define FAKE_SONARR_SERIES_URL FAKE_SONARR_URL "series"
#define FAKE_SONARR_EPISODES_URL FAKE_SONARR_URL "episode?" /* a prefix */

typedef struct fake_episode {
    int season, number;
    long long tvdb;         /* Episode tvdbId; 0 = none */
    const char *title;      /* NULL = "Episode <number>" */
    const char *air;        /* airDateUtc (ISO 8601); airDate is its first 10 characters; NULL = none */
    long long file;         /* episodeFileId; 0 = no file. Episodes with the same id share the file. */
    const char *date_added; /* the file's dateAdded; NULL = "2026-01-01T00:00:00Z" */
    int runtime;            /* minutes; 0 = 45 */
} fake_episode;

typedef struct fake_series {
    long long id;   /* Sonarr id; 0 = position + 1 */
    long long tvdb; /* 0 = none */
    const char *title;
    const char *sort_title; /* NULL = lower-cased title */
    int year;
    /* Image tokens, as fake_movie's. */
    const char *poster;
    bool no_poster;
    const char *fanart;
    const char *clearlogo;
    double rating; /* Sonarr's rating; 0 = 8.1 */
    const fake_episode *episodes;
    size_t episode_count;
    /* Extra text folded into the statistics, to make them change without
     * changing the Episodes (Sonarr's sizeOnDisk after an upgrade). */
    const char *stats;
    /* A NULL-terminated list of alternateTitles. */
    const char *const *alternates;
    double fps; /* every file's mediaInfo.videoFps; 0 = no mediaInfo */
    const char *path; /* the Series folder ("path" in /series); NULL = "/tv/<title>" */
    /* Each Episode's file path, by index into `episodes`; NULL (or a NULL
     * entry) = "/tv/<title>/SxxEyy.mkv". Kept here, not on fake_episode,
     * because tests initialise fake_episode by position. */
    const char *const *file_paths;
    /* Each Episode's mediaInfo.videoDynamicRangeType (with fps), by the
     * same index; NULL (or a NULL entry) = none (ticket 03). */
    const char *const *dynamic_ranges;
    /* Media Facts, by the same index (NULL or a NULL entry = none): each
     * Episode's overview (not escaped), its file's mediaInfo as a JSON
     * object (in place of fps's), and its file's size (0 = 1000). */
    const char *const *overviews;
    const char *const *media_infos;
    const long long *sizes;
} fake_series;

char *fake_sonarr_series_json(const fake_series *series, size_t count);
char *fake_sonarr_episodes_json(const fake_series *series, size_t index);
/* The /episode URL for one Series id. malloc'd. */
char *fake_sonarr_episodes_url(long long series_id);
/* Answers /series with that array and each Series' /episode call with its
 * Episodes (replacing earlier answers). */
void fake_sonarr_serve(fake_http *http, const fake_series *series, size_t count);

#endif
