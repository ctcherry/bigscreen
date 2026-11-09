/*
 * The core's five ports.
 *
 * The headless core never touches the outside world directly: no time(),
 * clock_gettime(), sleep(), open(), stat(), sockets or threads. Everything
 * goes through one of these vtables, which the platform fills with real
 * adapters (src/platform/) and the tests fill with fakes (tests/core/).
 * SQLite on catalog.db/state.db and the log sink are the only exceptions.
 *
 * Each port is a struct of function pointers plus a `self` pointer that is
 * passed back on every call. To extend a port, append a member and update
 * the real adapter and the fake; a NULL member means "not supported yet".
 *
 * Answers that arrive later (Player events, display-mode applied/failed)
 * are delivered back into the core by the platform loop through the
 * bs_core_on_* functions in core.h, on the core's single thread.
 */
#ifndef BS_PORTS_H
#define BS_PORTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Clock -------------------------------------------------------------- */

typedef struct bs_clock_port {
    void *self;
    /* Monotonic milliseconds, for timers, deadlines and animations. */
    int64_t (*monotonic_ms)(void *self);
    /* Wall-clock milliseconds since the Unix epoch, for Arrival, last-played
     * times and "as of 2 hours ago". */
    int64_t (*wall_ms)(void *self);
} bs_clock_port;

/* ---- Filesystem ------------------------------------------------------------ */
/*
 * Every file the core looks at: the Media Share, plus the config file, the
 * API key files and the XDG dirs (the spec's "Media Share filesystem" port,
 * widened to all files; ADR 0008). Functions return 0 or an errno value, so
 * failures can be classified (ENOENT, EACCES, EIO, ...). A fake can also
 * "hang" a path to stand in for a stuck CIFS mount.
 */

typedef struct bs_fs_stat {
    bool is_dir;
    int64_t size;
    unsigned mode; /* permission bits, e.g. 0644 */
} bs_fs_stat;

typedef struct bs_fs_port {
    void *self;
    int (*stat)(void *self, const char *path, bs_fs_stat *out);
    /* Reads a whole (small) file; *data is NUL-terminated, free() it. */
    int (*read_file)(void *self, const char *path, char **data, size_t *len);
    /* Creates a new file with the given mode; EEXIST if it is already there. */
    int (*create_file)(void *self, const char *path, const char *data, size_t len, unsigned mode);
    /* mkdir -p with the given mode for any directories it creates. */
    int (*make_dirs)(void *self, const char *path, unsigned mode);
    /* Can a new file be created in this directory? */
    int (*probe_writable_dir)(void *self, const char *path);
    /* Opens the file for reading and reads its first bytes, then closes it. */
    int (*probe_readable)(void *self, const char *path);
    /* The names of the folders directly inside `path` (no "." or "..", no
     * symlinks followed), in no particular order. *names is a malloc'd
     * array of malloc'd strings; free each, then the array. */
    int (*list_subdirs)(void *self, const char *path, char ***names, size_t *count);
} bs_fs_port;

/* ---- Catalog Source HTTP --------------------------------------------------- */
/*
 * GET only (ADR 0002). Synchronous: the core issues requests from its
 * catalog sync step; the real adapter (libcurl) may run them on the network
 * thread and the platform loop feeds results back. Sync tickets may add an
 * asynchronous variant beside `get`.
 */

typedef enum bs_http_outcome {
    BS_HTTP_OK,             /* got an HTTP response (any status) */
    BS_HTTP_TIMEOUT,
    BS_HTTP_CONNECT_FAILED, /* refused, DNS, unreachable */
    BS_HTTP_FAILED,         /* anything else; see `error` */
} bs_http_outcome;

typedef struct bs_http_request {
    const char *url;
    const char *api_key; /* sent as X-Api-Key; may be NULL */
    int timeout_ms;
} bs_http_request;

typedef struct bs_http_response {
    bs_http_outcome outcome;
    long status;   /* HTTP status when outcome == BS_HTTP_OK */
    char *body;    /* NUL-terminated, owned by the response */
    size_t body_len;
    char *error;   /* human-readable detail, owned by the response */
} bs_http_response;

void bs_http_response_clear(bs_http_response *response);

typedef struct bs_http_port {
    void *self;
    void (*get)(void *self, const bs_http_request *request, bs_http_response *out);
} bs_http_port;

/* ---- Player ------------------------------------------------------------- */

typedef struct bs_player_option {
    const char *name;
    const char *value;
} bs_player_option;

typedef struct bs_player_load {
    const char *path;
    double start_s;
    bool paused;
    const bs_player_option *options; /* applied in order, after defaults */
    size_t option_count;
} bs_player_load;

typedef struct bs_player_port {
    void *self;
    int (*load)(void *self, const bs_player_load *load);
    void (*set_pause)(void *self, bool paused);
    void (*seek)(void *self, double position_s, bool exact);
    void (*set_audio_track)(void *self, int64_t track_id);
    void (*set_subtitle_track)(void *self, int64_t track_id); /* 0 = off */
    void (*stop)(void *self);
    void (*set_display_fps_override)(void *self, double fps);
} bs_player_port;

typedef enum bs_player_event_kind {
    BS_PLAYER_TIME_POS,
    BS_PLAYER_DURATION,
    BS_PLAYER_PERCENT_POS,
    BS_PLAYER_PAUSE,
    BS_PLAYER_CACHE_STATE,
    BS_PLAYER_TRACK_LIST,
    BS_PLAYER_CHAPTER_LIST,
    BS_PLAYER_DISPLAY_FPS,
    BS_PLAYER_END_FILE,
    BS_PLAYER_RENDER_UPDATE,
} bs_player_event_kind;

typedef struct bs_player_event {
    bs_player_event_kind kind;
    double number;      /* time-pos, duration, percent-pos, display-fps */
    bool flag;          /* pause; cache idle */
    const char *text;   /* end-file reason / error, raw JSON for lists */
} bs_player_event;

/* ---- Display Mode Switcher ------------------------------------------------- */

typedef struct bs_display_mode {
    int width;
    int height;
    double refresh_hz;
} bs_display_mode;

typedef struct bs_display_port {
    void *self;
    /* false when the backend can't switch (gamescope, X11, ...). */
    bool (*current_mode)(void *self, bs_display_mode *out);
    /* Asks for a mode; the answer comes back as bs_core_on_display_result. */
    bool (*request_mode)(void *self, const bs_display_mode *mode);
} bs_display_port;

/* ---- All five --------------------------------------------------------------- */

typedef struct bs_ports {
    const bs_clock_port *clock;
    const bs_fs_port *fs;
    const bs_http_port *http;
    const bs_player_port *player;
    const bs_display_port *display;
} bs_ports;

#endif
