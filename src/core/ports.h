/*
 * The core's six ports.
 *
 * The headless core never touches the outside world directly: no time(),
 * clock_gettime(), sleep(), open(), stat(), sockets or threads. Everything
 * goes through one of these vtables, which the platform fills with real
 * adapters (src/platform/) and the tests fill with fakes (tests/core/).
 * SQLite on catalog.db/state.db and the log sink are the only exceptions.
 *
 * Each port is a struct of function pointers plus a `self` pointer that is
 * passed back on every call. Above each port, "Required:" lists the members
 * every adapter and fake must set, which the core calls without looking,
 * and "Optional:" the ones that may be NULL ("not supported"), which the
 * core checks before every call. To extend a port, append a member, list it
 * in one of the two, and update the real adapter and the fake.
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

#include "core/util.h"

/* ---- Clock -------------------------------------------------------------- */

/* Required: monotonic_ms, wall_ms. */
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
 * "hang" a path to stand in for a stuck CIFS mount. A share the server
 * doesn't have is ENOENT, a server that isn't found or isn't answering is
 * EHOSTUNREACH, and one more code that isn't an errno is below
 * (core/fs_errors.h words them all).
 */

/* The OS couldn't sign in to a share's server with the credentials it has
 * (Windows' ERROR_LOGON_FAILURE). Not an errno: far above all of them. */
#define BS_FS_ESIGNIN 31326

typedef struct bs_fs_stat {
    bool is_dir;
    int64_t size;
    /* Can anyone but the owner (and the OS's own accounts) read it? POSIX:
     * any group or other bit; Windows: the file's DACL (fs_win32.c). */
    bool others_can_read;
} bs_fs_stat;

/* What probe_start found. Valid only during bs_core_on_fs_result. */
typedef struct bs_fs_probe_result {
    int err;        /* the file: 0, or an errno value or BS_FS_ESIGNIN, as probe_readable gives */
    bool share_up;  /* err != 0: does the Media Share itself answer? Always true when err == 0 */
    int root_err;   /* what stat said of the share root: 0 or a code; -1 = not asked
                     * (err == 0, no root given, or err already says the server can't be reached) */
} bs_fs_probe_result;

/* Required: stat, read_file, create_file, make_dirs, probe_writable_dir,
 * probe_readable, list_subdirs.
 * Optional: probe_start.
 * Paths are borrowed: an adapter that keeps one past the call copies it. */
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
    /* The asynchronous start check, for a file on a Media Share that may
     * hang (a stuck CIFS mount would freeze the window). Returns at once.
     * On another thread the adapter runs
     * bs_fs_probe_classify(port, path, share_root) (core/fs_errors.h) and
     * the result comes back on the core's thread as
     * bs_core_on_fs_result(core, id, &result). `share_root` is the
     * [[path_map]] rule's `to` folder the path is under (NULL: none known;
     * any failure then counts the share as down). Both strings are copied
     * before probe_start returns. The answer may arrive during probe_start
     * itself (the test fake does that), so register the id first. Every
     * started probe gets exactly one answer, however long the share takes.
     * After the answer the core asks that share nothing more
     * synchronously: what it needs is in the result.
     * An adapter that offers probe_start must let stat, probe_readable and
     * list_subdirs be called from that thread while the core's thread
     * calls any member.
     * NULL: the core calls bs_fs_probe_classify itself. */
    void (*probe_start)(void *self, const char *path, const char *share_root, uint64_t id);
    /* How this host spells paths (util.h): roots, and how a person reads
     * them. Every path the core joins, checks or shows follows it. Zero
     * (a fake that doesn't set it) is posix. */
    bs_path_style path_style;
} bs_fs_port;

/* ---- Catalog Source HTTP --------------------------------------------------- */
/*
 * GET only (ADR 0002). Two ways to ask:
 *   - `get` is synchronous. Only the CLI-only paths that never run the loop
 *     use it (--check, `paths`): it would stall the window.
 *   - `start` is asynchronous. The adapter runs the request elsewhere (the
 *     libcurl adapter: on its network thread) and the answer comes back on
 *     the core's thread as bs_core_on_http_response(core, id, response),
 *     carrying the caller's `id`. The answer may arrive during `start`
 *     itself (the test fake does that), so the core must be ready for it
 *     before calling `start`. Every started request gets exactly one answer.
 *     A request may wait inside the adapter before it is sent (the libcurl
 *     adapter sends at most 4 at a time to one host, oldest first).
 *     `timeout_ms` counts from when the request is sent, not from `start`,
 *     so the core may start any number at once and none times out unsent.
 *     Nothing bounds the wait itself: behind a host that has stopped
 *     answering, a request waits for the ones ahead of it to time out.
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
    /* A reply larger than this fails ("reply too large"); 0 = the
     * adapter's own limit (256 MB, for the catalog). */
    size_t max_body;
} bs_http_request;

typedef struct bs_http_response {
    bs_http_outcome outcome;
    long status;   /* HTTP status when outcome == BS_HTTP_OK */
    char *body;    /* NUL-terminated, owned by the response */
    size_t body_len;
    char *error;   /* human-readable detail, owned by the response */
} bs_http_response;

void bs_http_response_clear(bs_http_response *response);

/* Required: get.
 * Optional: start (NULL: no network; a sync ends at once and keeps the
 * last good catalog). The port itself may be NULL, as start.
 * The request and its strings (url, api_key) are borrowed: they need live
 * only for the call, and an adapter that sends later copies them (the
 * libcurl adapter does). */
typedef struct bs_http_port {
    void *self;
    void (*get)(void *self, const bs_http_request *request, bs_http_response *out);
    void (*start)(void *self, const bs_http_request *request, uint64_t id);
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
    int cache_mb; /* the read-ahead cache ([playback] cache_mb), MiB; 0 = mpv's own */
    /* The core's id for this load, never 0 (bs_core_next_request_id). Every
     * event about this file carries it back as bs_player_event.load_id. */
    uint64_t id;
    /* HDR output (.scratch/hdr-output): false when [playback] hdr = "off"
     * or the title's own choice is off; then an HDR file goes out as SDR,
     * as before. True lets the adapter send HDR10 where it can. */
    bool hdr_allowed;
} bs_player_load;

/*
 * The Player (spec module 13): the libmpv adapter (src/ui/player_mpv.c) or
 * the test fake. Commands return at once; what happens comes back later as
 * bs_player_events through bs_core_on_player_event, on the core's thread.
 *
 * A load opens the file paused at start_s and answers with BS_PLAYER_LOADED
 * once the first frame is ready (or BS_PLAYER_END_FILE with
 * BS_PLAYER_END_ERROR when it can't be played); the core then unpauses.
 * `load` returns 0, or -1 when the command itself was refused (no window,
 * mpv failed to start). After `stop`, or after a later `load`, the adapter
 * sends no more events with the earlier id; the core also drops any event
 * whose `load_id` is not 0 and not the current session's, so an old file's
 * end can never close a new session.
 * `options` are the config's [mpv] overrides: the adapter applies them
 * after its own defaults, and never overrides them with its own per-file
 * settings (video-sync, the 2160p HDR clip settings, HDR output's
 * target-trc/target-prim, display-fps-override; an [mpv] target-trc or
 * target-prim keeps a file SDR, ADR 0014).
 * `cache_mb` sizes the read-ahead cache (ticket 30): applied after the
 * defaults and before `options`, so [mpv] can still change any of it.
 */
/* Required: load, set_pause, seek, stop.
 * Optional: set_audio_track, set_subtitle_track, set_display_fps_override,
 * release_audio, set_hdr_allowed, request_stats. The port itself may be
 * NULL (mpv couldn't start): nothing plays. The load and its strings are
 * borrowed for the call. */
typedef struct bs_player_port {
    void *self;
    int (*load)(void *self, const bs_player_load *load);
    void (*set_pause)(void *self, bool paused);
    void (*seek)(void *self, double position_s, bool exact);
    void (*set_audio_track)(void *self, int64_t track_id);
    void (*set_subtitle_track)(void *self, int64_t track_id); /* 0 = off */
    void (*stop)(void *self);
    void (*set_display_fps_override)(void *self, double fps);
    /* Ticket 52 (BIGSCREEN_EXP_AUDIO_AFTER_HOLD, off by default): how long
     * the audio device may stay open after the Player's audio stops (a
     * pause, a stop, the end of the file). With PipeWire the HDMI PCM keeps
     * running until WirePlumber suspends the idle sink, 5 s later. > 0: the
     * core asks no display mode change until that long after audio last
     * played. 0: it doesn't wait (as before). */
    int audio_release_ms;
    /* Ticket 52c (NULL: the core waits audio_release_ms): close
     * the audio device now. Once the Player's audio output has closed (or
     * it is paused), the adapter suspends the idle sinks (pipewire-pulse,
     * ui/audio_sink.h) and answers with exactly one
     * BS_PLAYER_AUDIO_RELEASED (asked again before that answer: one
     * answer in all, from a release made after the last ask); the core
     * asks it only with audio_release_ms > 0, before a mode change, and
     * keeps audio_release_ms as the cap and the fallback. */
    void (*release_audio)(void *self);
    /* HDR output (.scratch/hdr-output; NULL: no HDR output): the Playback
     * Overlay's HDR choice for the playing file, applied at once (as
     * bs_player_load.hdr_allowed for the next file). */
    void (*set_hdr_allowed)(void *self, bool allowed);
    /* The Info Panel (NULL: no panel, and no Info button): read the
     * playing file's stats without blocking, answered with one
     * BS_PLAYER_STATS for the file playing when it was asked (none when no
     * file plays, or it ends first). The core asks about once a second,
     * only while the panel shows. */
    void (*request_stats)(void *self);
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
    /* Appended by ticket 09: the loaded file's first frame is ready (still
     * paused). number = the video height in pixels, 0 if unknown. */
    BS_PLAYER_LOADED,
    /* Appended by ticket 52c: the answer to release_audio. number = 1 when
     * the audio device is closed, 0 when it couldn't be (not
     * pipewire-pulse, no sound server, refused); also between sessions. */
    BS_PLAYER_AUDIO_RELEASED,
    /* Appended by the Info Panel: the answer to request_stats (stats). */
    BS_PLAYER_STATS,
} bs_player_event_kind;

/* Why a file ended (BS_PLAYER_END_FILE). */
typedef enum bs_player_end_reason {
    BS_PLAYER_END_EOF,   /* played to the end */
    BS_PLAYER_END_STOP,  /* stopped by a command */
    BS_PLAYER_END_ERROR, /* couldn't open, demux or decode it; see text */
    BS_PLAYER_END_OTHER, /* quit, redirect, ... */
} bs_player_end_reason;

/* One entry of mpv's chapter-list (BS_PLAYER_CHAPTER_LIST). */
typedef struct bs_player_chapter {
    double start_s;
    const char *title; /* NULL when the file has none */
} bs_player_chapter;

/* One audio or subtitle track of mpv's track-list (BS_PLAYER_TRACK_LIST;
 * appended by ticket 13). Strings are NULL when the file has none. */
typedef struct bs_player_track {
    int64_t id; /* mpv's track id, for set_audio_track / set_subtitle_track */
    bool audio; /* audio, else subtitles */
    const char *lang;          /* as tagged: "eng", "en", "und", ... */
    const char *title;
    const char *codec;         /* "truehd", "eac3", "subrip", "hdmv_pgs_subtitle", ... */
    const char *codec_profile; /* "Dolby TrueHD + Dolby Atmos", "DTS-HD MA", ... */
    int channels;              /* audio: 2, 6, 8; 0 = unknown */
    bool is_default;
    bool forced;
    bool external;
    bool hearing_impaired;     /* mpv's flag where the file has it */
    bool selected;             /* what mpv has playing now */
} bs_player_track;

/* What the Player reports about the playing file for the Info Panel
 * (BS_PLAYER_STATS), as mpv names things. NULL strings, negative numbers
 * and NAN are unknown. */
typedef struct bs_player_stats {
    const char *video_codec;  /* "hevc", "h264", "av1" */
    int64_t width, height;    /* the decoded picture */
    const char *pixel_format; /* "p010", "yuv420p": the hardware surface's when decoded in hardware */
    const char *hwdec;        /* hwdec-current: "vaapi", "d3d11va-copy", "no" */
    const char *transfer;     /* video-params/gamma: "pq", "hlg", "bt.1886" */
    const char *primaries;    /* "bt.2020", "bt.709" */
    bool hdr10_out;           /* mpv renders PQ/BT.2020 now, as it confirmed (ADR 0014) */
    /* An HDR source that goes out as SDR: why ("desktop SDR", "HDR off");
     * NULL otherwise. */
    const char *sdr_why;
    unsigned mastering_nits;  /* HDR10 out: the mastering peak sent, cd/m²; 0 = unknown */
    unsigned max_cll;         /* HDR10 out: MaxCLL sent; 0 = none */
    double display_fps;       /* the refresh rate mpv paces to */
    const char *video_sync;   /* "display-resample", "audio" */
    double video_bitrate;     /* bits a second */
    double audio_bitrate;
    int64_t dropped;          /* frames the output dropped (frame-drop-count) */
    int64_t decoder_dropped;  /* frames the decoder dropped */
    int64_t mistimed;         /* frames shown off their vsync (display sync only) */
    double avsync;            /* mpv's last A/V difference, in seconds */
    /* The audio output: the driver and what it was opened with, as
     * "pipewire · 48000 Hz 7.1 (8 ch, floatp)"; NULL while it is closed. */
    const char *audio_out;
    double cache_s;           /* demuxer-cache-duration: seconds read ahead */
    double cache_bytes;       /* bytes read ahead (demuxer-cache-state fw-bytes) */
    double cache_speed;       /* bytes a second being read */
} bs_player_stats;

typedef struct bs_player_event {
    bs_player_event_kind kind;
    double number;      /* time-pos, duration, percent-pos, display-fps; LOADED: height */
    bool flag;          /* pause; cache idle */
    /* END_FILE with BS_PLAYER_END_ERROR: mpv's error ("loading failed"),
     * else NULL; valid only during the call. */
    const char *text;
    bs_player_end_reason end_reason; /* END_FILE (appended by ticket 09) */
    /* LOADED (appended by ticket 10): the content's frame rate, mpv's
     * container-fps, else estimated-vf-fps; 0 = unknown. */
    double fps;
    /* CHAPTER_LIST (appended by ticket 12): the whole list, in file order,
     * each time it changes; valid only during the call. */
    const bs_player_chapter *chapters;
    size_t chapter_count;
    /* TRACK_LIST (appended by ticket 13): the audio and subtitle tracks, in
     * file order, sent at the first frame and each time they change; valid
     * only during the call. */
    const bs_player_track *tracks;
    size_t track_count;
    /* END_FILE (appended by ticket 21): the last error or warning mpv
     * logged for the file (e.g. "Failed to initialize a decoder for codec
     * 'av1'.", "Input/output error"), NULL if none; for classifying the
     * failure (core/failure.h). Also set on an EOF, which a read error can
     * cause partway through. Valid only during the call. */
    const char *detail;
    /* LOADED (appended for HDR output, ADR 0014): the file is HDR (PQ or
     * HLG) and could go out as HDR10 here (a 10-bit window, a compositor
     * that takes PQ, no [mpv] target of the user's), whether or not it does
     * now: the Playback Overlay offers its HDR item. */
    bool hdr_offer;
    /* The load this event is about (bs_player_load.id). 0 = about no file
     * (AUDIO_RELEASED, DISPLAY_FPS), or from a Player that doesn't say (the
     * test fake, the bench's stand-in): then it is taken as the current
     * session's. The libmpv adapter always says. */
    uint64_t load_id;
    /* STATS (appended by the Info Panel); valid only during the call. */
    const bs_player_stats *stats;
} bs_player_event;

/* ---- Display Mode Switcher ------------------------------------------------- */

typedef enum bs_display_hdr {
    BS_DISPLAY_HDR_KEEP = 0, /* in a request: leave it; from current_mode: not known */
    BS_DISPLAY_HDR_OFF,
    BS_DISPLAY_HDR_ON,
} bs_display_hdr;

typedef struct bs_display_mode {
    int width;
    int height;
    double refresh_hz;
    /* Appended by HDR output's ticket 03 (ADR 0014): the Display's HDR
     * (current_mode: its state, KEEP where the OS doesn't say; a request:
     * what to set it to, KEEP leaves it, in the same change as the rate),
     * and whether the adapter can set it (current_mode only). */
    bs_display_hdr hdr;
    bool hdr_capable;
} bs_display_mode;

/*
 * The Display Mode Switcher (spec module 14): the shared adapter
 * (src/platform/display_port.c over the per-OS backend in
 * src/display/display_os.h, Wayland on Linux) or the test fake. The
 * core decides when and to what rate (core/display_rules.h,
 * core/playback_switch.c); the adapter finds the output's mode, keeps the
 * marker (ADR 0006) and talks to the compositor.
 *
 * request_mode and restore_mode return false when nothing was asked (no
 * backend that switches, no such mode, the marker couldn't be written);
 * otherwise exactly one answer comes back later as
 * bs_core_on_display_result(core, applied), on the core's thread, in the
 * order asked. The core keeps at most one request in flight.
 *
 * Display loss (ticket 17): the adapter reports its Display gone and back,
 * by name, through the same drain, as bs_core_on_display_gone and
 * bs_core_on_display_back. The policy (the grace, pausing, the backstop on
 * return) is the core's (core/playback_loss.c).
 *
 * The mode changed under us (ticket 241): the Display stayed, but its mode
 * is not the one last seen and no request of ours was in flight (Windows
 * putting it back to 60 Hz when the TV came back on behind the AVR). The
 * adapter reports it through the same drain, as
 * bs_core_on_display_mode_changed; its own switches and restores never
 * do. The core decides (core/playback_loss.c).
 */
/* Optional: every member (the bench's stand-in has only current_mode and
 * request_mode; the test fake has no backstop). The port itself may be
 * NULL: no switching. */
typedef struct bs_display_port {
    void *self;
    /* false when the backend can't switch (gamescope, X11, ...). */
    bool (*current_mode)(void *self, bs_display_mode *out);
    /* A switch: the adapter first writes the mode the display had before
     * the first switch to the marker (unless one is there already). */
    bool (*request_mode)(void *self, const bs_display_mode *mode);
    /* Appended by ticket 10: puts back the mode the display had before the
     * first switch (`mode`); once applied the adapter deletes the marker. */
    bool (*restore_mode)(void *self, const bs_display_mode *mode);
    /* Appended by ticket 17 (Display loss). The Display is gone, or the
     * answer didn't come in time (PB-12): drop the request in flight,
     * whose answer (if one ever comes) isn't delivered. The marker stays. */
    void (*forget)(void *self);
    /* The Display is back: the startup backstop against the marker (put
     * back the mode it names, or delete it if the Display already has
     * that mode). true when a mode was put back, `from` -> `to` (for the
     * TV/AVR's re-lock). */
    bool (*backstop)(void *self, bs_display_mode *from, bs_display_mode *to);
} bs_display_port;

/* ---- Artwork Pipeline ------------------------------------------------------- */
/*
 * The core decides which art is needed; the platform fetches, decodes,
 * resizes and caches it (spec module 10). After each Catalog Sync the core
 * asks for every Library Title's art by image handle (the opaque strings in
 * the Screen Model, which change whenever the image does) and forgets the
 * handles that went away (removed Titles, replaced images), whose cached
 * files the adapter deletes. A handle already cached costs the adapter a
 * stat, so asking again after every sync is cheap and retries failures.
 * Nothing comes back to the core: the renderer finds the cached variants
 * by handle, and a failed download is only logged (the card keeps its
 * title placeholder).
 */

typedef enum bs_artwork_role {
    BS_ARTWORK_POSTER,     /* fetched; a poster card (and maybe a backdrop fallback) */
    BS_ARTWORK_FANART,     /* fetched; a backdrop and a landscape card */
    BS_ARTWORK_CLEARLOGO,  /* fetched; a size-capped PNG with alpha */
    BS_ARTWORK_TITLE_CARD, /* generated from `title`/`year`: the poster when there is none */
} bs_artwork_role;

typedef struct bs_artwork_job {
    const char *handle;  /* names the cached files */
    bs_artwork_role role;
    const char *url;     /* the original, through mediacover; NULL for a title card */
    const char *api_key; /* sent as X-Api-Key with `url` */
    const char *title;   /* for a title card */
    int year;            /* for a title card; 0 = unknown */
    /* The Title has no fanart, so also make a blurred, darkened backdrop
     * from this poster or title card. */
    bool backdrop_fallback;
} bs_artwork_job;

/* Optional: every member, and the port itself (bs_ports.artwork). The job
 * and its strings are borrowed: request copies them. */
typedef struct bs_artwork_port {
    void *self;
    /* Queues the job (copying it); returns at once. */
    void (*request)(void *self, const bs_artwork_job *job);
    /* Deletes that handle's cached files. */
    void (*forget)(void *self, const char *handle);
    /* Holds downloads while playback runs (spec: images wait until it stops). */
    void (*set_paused)(void *self, bool paused);
    /* Deletes every cached file whose handle is not one of these `count`
     * (the catalog's every handle), in the background: what a forget
     * missed (one overtaken by a download in progress, or still queued at
     * exit; PL-8). The core calls it once a run, after the first good sync
     * of both Catalog Sources, and never with an empty set. */
    void (*keep_only)(void *self, const char *const *handles, size_t count);
} bs_artwork_port;

/* ---- All six ---------------------------------------------------------------- */

typedef struct bs_ports {
    const bs_clock_port *clock;
    const bs_fs_port *fs;
    const bs_http_port *http;
    const bs_player_port *player;
    const bs_display_port *display;
    const bs_artwork_port *artwork; /* may be NULL: no art (CLI-only paths) */
} bs_ports;

#endif
