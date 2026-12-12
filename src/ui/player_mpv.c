/* The libmpv Player adapter; see player_mpv.h. */
#include "ui/player_mpv.h"

#include <epoxy/gl.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/refresh_count.h"
#include "platform/switches.h"
#include "osfile/mono.h"
#include "ui/audio_sink.h"
#include "ui/hdmi_audio.h"
#include "ui/hdmi_eld.h"
#include "ui/hdr_rules.h"
#include "ui/hdr_surface.h"
#include "ui/log_repeat.h"
#include "ui/mpv_cache.h"
#include "ui/mpv_files.h"
#include "ui/mpv_last_error.h"
#include "ui/mpv_lazy.h"
#include "ui/mpv_setup.h"
#include "ui/mpv_stop.h"

/* Observed properties, by reply id. */
enum {
    OBS_TIME_POS = 1,
    OBS_DURATION,
    OBS_PERCENT_POS,
    OBS_PAUSE,
    OBS_CACHE_IDLE,
    OBS_DISPLAY_FPS,
    OBS_HWDEC,
    OBS_CHAPTER_LIST,
    OBS_TRACK_LIST,
    OBS_AUDIO_OUT, /* audio-out-params: the AO opened, closed or changed format (ticket 52) */
};

/* The reply id of an asynchronous loadfile: this plus the load's id
 * (bs_player_load.id), so its reply names its load. */
#define LOAD_REPLY_BASE 0x100000000ULL
/* Asynchronous gets for the log, below PROBE_REPLY_BASE (probe_answer
 * ignores them). Nothing after an mpv has started is read synchronously
 * except at a file's first frame (ADR 0005's amendment). */
enum { GET_CURRENT_AO = 200, GET_AUDIO_CHANNELS, GET_CACHE_STATE };
/* The Info Panel's gets (port_request_stats): this plus the index into
 * stats_props, also below PROBE_REPLY_BASE. */
#define STATS_REPLY_BASE 300

/* What the Info Panel asks mpv for, each time, in this order (replies come
 * in request order: the last one completes the batch). The rest of
 * bs_player_stats is what the adapter already holds. */
enum {
    ST_CODEC,
    ST_W,
    ST_H,
    ST_HW_PIXFMT,
    ST_PIXFMT,
    ST_PRIMARIES,
    ST_DISPLAY_FPS,
    ST_VIDEO_SYNC,
    ST_VIDEO_BITRATE,
    ST_AUDIO_BITRATE,
    ST_DROPPED,
    ST_DECODER_DROPPED,
    ST_MISTIMED,
    ST_AVSYNC,
    ST_CACHE_S,
    ST_CACHE_STATE,
    ST_CACHE_SPEED,
    STATS_COUNT
};
static const struct {
    const char *name;
    mpv_format format;
} stats_props[STATS_COUNT] = {
    [ST_CODEC] = {"current-tracks/video/codec", MPV_FORMAT_STRING},
    [ST_W] = {"video-params/w", MPV_FORMAT_INT64},
    [ST_H] = {"video-params/h", MPV_FORMAT_INT64},
    [ST_HW_PIXFMT] = {"video-params/hw-pixelformat", MPV_FORMAT_STRING},
    [ST_PIXFMT] = {"video-params/pixelformat", MPV_FORMAT_STRING},
    [ST_PRIMARIES] = {"video-params/primaries", MPV_FORMAT_STRING},
    [ST_DISPLAY_FPS] = {"display-fps", MPV_FORMAT_DOUBLE},
    [ST_VIDEO_SYNC] = {"video-sync", MPV_FORMAT_STRING},
    [ST_VIDEO_BITRATE] = {"video-bitrate", MPV_FORMAT_DOUBLE},
    [ST_AUDIO_BITRATE] = {"audio-bitrate", MPV_FORMAT_DOUBLE},
    [ST_DROPPED] = {"frame-drop-count", MPV_FORMAT_INT64},
    [ST_DECODER_DROPPED] = {"decoder-frame-drop-count", MPV_FORMAT_INT64},
    [ST_MISTIMED] = {"mistimed-frame-count", MPV_FORMAT_INT64},
    [ST_AVSYNC] = {"avsync", MPV_FORMAT_DOUBLE},
    [ST_CACHE_S] = {"demuxer-cache-duration", MPV_FORMAT_DOUBLE},
    [ST_CACHE_STATE] = {"demuxer-cache-state", MPV_FORMAT_NODE},
    [ST_CACHE_SPEED] = {"cache-speed", MPV_FORMAT_DOUBLE},
};
/* A stop's file probe (mpv_stop.h): this plus the probe's number. */
#define PROBE_REPLY_BASE 0x10000
/* HDR output: the reply to a target-trc set, this plus its number (and
 * TARGET_PQ_FLAG when it was "pq"), so mpv's confirmation says what it
 * renders now. */
#define TARGET_REPLY_BASE 0x80000000ULL
#define TARGET_PQ_FLAG 0x40000000ULL

/* Subtitles: text subtitles (SRT) in Inter at 10-foot size with a soft
 * shadow. The size is mpv's, in units of a 720-line screen. */
static const bs_player_option defaults[] = {
    {"vo", "libmpv"},
    {"profile", "fast"},
    {"hwdec", NULL}, /* the platform's (bs_mpv_player_create) */
    {"osc", "no"},
    {"input-default-bindings", "no"},
    {"input-vo-keyboard", "no"},
    {"terminal", "no"},
    {"idle", "yes"},
    {"keep-open", "no"},
    {"video-sync", "audio"}, /* until the first frame shows the resolution */
    {"sub-font", "Inter"},
    {"sub-font-size", "44"},
    {"sub-border-size", "1.6"},
    {"sub-border-color", "#B0000000"},
    {"sub-shadow-offset", "2.5"},
    {"sub-shadow-color", "#70000000"},
    {"sub-blur", "0.6"},
    {"sub-margin-y", "40"},
};

struct bs_mpv_player {
    bs_player_port port;
    char *font_dir;
    char *hwdec; /* the platform's default */
    SDL_Window *window;
    mpv_handle *mpv;
    mpv_render_context *gl;
    bool failed;          /* mpv wouldn't start: refuse loads */
    void (*_Atomic wake)(void);
    atomic_bool frame_flag; /* the render-update callback fired */
    /* The [mpv] overrides' names: never overridden per file. */
    bs_mpv_names user;
    /* The files loaded on this handle, by load id, and which of them the
     * core still follows (mpv_files.h): every event about a file carries
     * its id, and a stopped or replaced file's events go no further. */
    bs_mpv_files files;
    bool entry_warned; /* a loadfile reply came without its playlist entry (logged once) */
    /* Ticket 21. The last error and the last warning mpv logged since the
     * load, kept apart with when each came: an end-file's detail is a
     * recent error only (mpv_last_error.h). */
    bs_mpv_last_error last_error;
    /* A stop whose end-file hasn't come: on a hung Media Share mpv's
     * demuxer thread sits in a kernel read that `stop` can't interrupt,
     * and that handle never plays again, and mpv_terminate_destroy would
     * block until the read returns (found with a FUSE file whose reads
     * block; a FIFO is cancelled fine). A slow teardown (software 4K
     * decode) can also take seconds. A handle that hasn't finished stopping
     * in time is abandoned: the next load starts a fresh one, and quitting
     * doesn't wait for it. When, and how the two are told apart: mpv_stop.h. */
    bs_mpv_stop stop;
    int64_t cache_log_ns; /* the last demuxer cache debug line (log_cache_state) */
    /* Ticket 52: the HDMI ELD logged when the AO opened, checked again
     * when audio first starts (after the hold). */
    char eld[512];
    bool audio_started;
    /* Ticket 261: the HDMI audio line (hdmi_audio.h), taken a little after
     * each Play and logged when it differs from the last one taken in
     * this run (kept across files and mpv handles). */
    bs_hdmi_audio_watch hdmi;
    char ao_layout[72]; /* audio-out-params as "<channels> (<count> ch)", for that line */
    /* For the log, from what mpv sent by itself: hwdec-current's last
     * value ("" until one came), audio-out-params as "<rate> Hz <channels>
     * (<count> ch, <format>)", and current-ao's reply. */
    char hwdec_now[32];
    /* The first-frame line waits for this file's hwdec-current, which mpv
     * sends by itself and may send after the first frame (under Wine it
     * does): its two halves, logged with the value when it comes, or with
     * "?" at the file's end if it never does. */
    bool first_frame_pending;
    char first_frame_head[96];
    char first_frame_tail[160];
    char ao_params[160];
    char ao_name[32];
    /* Ticket 52c (BIGSCREEN_EXP_AUDIO_AFTER_HOLD): closing the audio device
     * before a mode change. The sink connects on the first load. */
    bool release_on;       /* the flag is on and a sink can be made here */
    bs_audio_sink *sink;
    bool ao_open;          /* audio-out-params is set: mpv's AO is open */
    bool paused;           /* mpv's pause property */
    bool pause_known;      /* `paused` holds this mpv's first value: a change after it is logged (ticket 260) */
    bool release_wanted;   /* release_audio asked; the sink not yet asked (the AO is open, playing) */
    int64_t release_wanted_ns;
    bool release_running;  /* the sink was asked, its answer not delivered yet */
    bool release_again;    /* asked again meanwhile: that answer is dropped and the sink asked afresh */
    atomic_bool release_done; /* the sink answered (release_result holds it) */
    bs_audio_sink_result release_result;
    /* Ticket 51: a run of identical mpv lines is logged once, then counted. */
    bs_log_repeat repeat;
    char quit_name[BS_MPV_STOP_NAME]; /* the wait at quit's latest event, named (quit_next) */
    /* HDR output (.scratch/hdr-output, hdr_rules.h). The surface tag is
     * made at the first HDR file's first frame (hdr_tried), on Wayland
     * with a 10-bit framebuffer. The current file's transfer, metadata and
     * whether it may go out as HDR10, and what goes out now. */
    bs_hdr_surface *hdr_surface;
    bool hdr_tried;
    bool compose_failed;  /* the loop couldn't compose PQ frames: SDR for the rest of the run */
    int desktop_hdr_said; /* the desktop's HDR as last logged: -1 never, 0 off, 1 on */
    int fb_bits;          /* the window's bits a channel (bs_mpv_player_set_fb_bits) */
    bool hdr_allowed;
    bool hdr_file;        /* the current file's first frame is in (transfer and meta hold) */
    char transfer[16];
    bool uhd;
    bs_hdr_meta meta;
    double raw_max_luma; /* video-params/max-luma as mpv gave it, for the log */
    bs_hdr_out hdr_out;   /* the decision */
    /* What mpv renders, as it confirmed: PQ/BT.2020 (target-trc=pq
     * applied) or SDR. The loop composes and tags frames by this, not by
     * the decision, so a frame's pixels and its tag always agree. */
    bool mpv_pq;
    uint64_t target_sent; /* the latest target-trc set's number */
    const char *hdr_why;  /* the latest decision's reason for SDR (hdr_rules.h; static), "" for HDR10 */
    /* The Info Panel (port_request_stats): a batch of gets out, for which
     * file, and the answers so far, by stats_props index. */
    bool stats_out;
    uint64_t stats_file;
    struct stats_answer {
        bool ok;
        char text[48];
        int64_t integer;
        double number;
    } stats[STATS_COUNT];
};

static void flush_repeats(bs_mpv_player *p);
static void log_message(bs_mpv_player *p, const mpv_event_log_message *m);
static void on_sink_done(void *ctx, const bs_audio_sink_result *result);
static void hdr_reset(bs_mpv_player *p);
static void hdr_reapply(bs_mpv_player *p, const char *what);

static int64_t now_ns(void) { return bs_mono_ns(); } /* osfile/mono.h, as the loop's clock */

/* Leaves a handle that didn't finish stopping (and its render context) running, unreferenced.
 * `wait`: what the wait at quit read (NULL at a new load). */
static void abandon(bs_mpv_player *p, const char *why, const bs_mpv_stop_wait_result *wait)
{
    char line[1024];
    bs_mpv_stop_abandon_line(&p->stop, now_ns(), why, wait, line, sizeof line);
    BS_LOG_W("mpv", "%s", line);
    mpv_set_wakeup_callback(p->mpv, NULL, NULL);
    if (p->gl)
        mpv_render_context_set_update_callback(p->gl, NULL, NULL);
    p->mpv = NULL;
    p->gl = NULL;
    bs_mpv_stop_abandoned(&p->stop, now_ns(), why, wait);
    bs_mpv_files_reset(&p->files); /* its files go with it */
    p->ao_open = false; /* the next mpv's is closed */
    p->hdr_file = false, p->hdr_out = BS_HDR_OUT_SDR, p->mpv_pq = false; /* the next mpv starts SDR */
    p->stats_out = false; /* its answers never come */
}

/* ---- Setup ---------------------------------------------------------------- */

static void set_option(bs_mpv_player *p, const char *name, const char *value, const char *what)
{
    int rc = mpv_set_option_string(p->mpv, name, value);
    /* A libmpv built without Lua (the Flatpak's) has no OSC to turn off. */
    if (rc == MPV_ERROR_OPTION_NOT_FOUND && strcmp(name, "osc") == 0)
        BS_LOG_D("mpv", "no osc option: built without the OSC");
    else if (rc < 0)
        BS_LOG_W("mpv", "%s %s=%s was refused: %s", what, name, value, mpv_error_string(rc));
}

/* A per-file setting, unless [mpv] chose it. */
static void set_property(bs_mpv_player *p, const char *name, const char *value)
{
    if (bs_mpv_names_has(&p->user, name))
        return;
    mpv_set_property_async(p->mpv, 0, name, MPV_FORMAT_STRING, &value);
}

static void on_wakeup(void *ctx)
{
    bs_mpv_player *p = ctx;
    void (*wake)(void) = atomic_load(&p->wake);
    if (wake)
        wake();
}

static void on_update(void *ctx)
{
    bs_mpv_player *p = ctx;
    atomic_store(&p->frame_flag, true);
    on_wakeup(ctx);
}

static void *get_proc_address(void *ctx, const char *name)
{
    (void)ctx;
    return (void *)SDL_GL_GetProcAddress(name);
}

/* The cache settings mpv has, [mpv] overrides included, in one line;
 * byte sizes in MiB (mpv gives bytes), seconds without the decimals.
 * Once per mpv, at its start: the settings are per handle, and a fresh
 * handle has no file, so these synchronous reads can't wait on a read
 * blocked on the Media Share. */
static void log_cache(bs_mpv_player *p)
{
    static const char *const names[] = {"cache", "demuxer-max-bytes", "demuxer-max-back-bytes", "cache-secs",
                                        "cache-pause"};
    char line[256] = "";
    size_t len = 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char *v = mpv_get_property_string(p->mpv, names[i]);
        char shown[64];
        snprintf(shown, sizeof shown, "%s", v ? v : "?");
        char *end = NULL;
        if (v && strstr(names[i], "-bytes")) {
            long long bytes = strtoll(v, &end, 10);
            if (end != v && !*end)
                snprintf(shown, sizeof shown, bytes % (1 << 20) ? "%lld" : "%lldMiB",
                         bytes % (1 << 20) ? bytes : bytes >> 20);
        } else if (v && strcmp(names[i], "cache-secs") == 0) {
            double secs = strtod(v, &end);
            if (end != v && !*end)
                snprintf(shown, sizeof shown, "%.10g", secs);
        }
        mpv_free(v);
        int n = snprintf(line + len, sizeof line - len, "%s%s=%s", i ? " " : "", names[i], shown);
        if (n > 0 && (size_t)n < sizeof line - len)
            len += (size_t)n;
    }
    BS_LOG_I("mpv", "cache: %s", line);
}

static bool start_mpv(bs_mpv_player *p, const bs_player_load *load)
{
    if (p->mpv)
        return true;
    if (p->failed || !p->window)
        return false;
    int64_t t0 = bs_mono_ns();
    p->mpv = mpv_create();
    if (!p->mpv) {
        BS_LOG_E("mpv", "mpv_create failed");
        p->failed = true;
        return false;
    }
    for (size_t i = 0; i < sizeof defaults / sizeof defaults[0]; i++)
        set_option(p, defaults[i].name, defaults[i].value ? defaults[i].value : p->hwdec, "default");
    if (p->font_dir)
        set_option(p, "sub-fonts-dir", p->font_dir, "default");
    /* Only the interop the hwdec needs, so the render context doesn't load
     * every one mpv has (ticket 227); see mpv_setup.h. */
    const char *interop = bs_mpv_hwdec_interop(p->hwdec, load->options, load->option_count);
    if (interop)
        set_option(p, "gpu-hwdec-interop", interop, "default");
    /* The read-ahead cache ([playback] cache_mb, ticket 30), before [mpv]
     * so an [mpv] cache option still wins. */
    bs_mpv_cache cache;
    bs_mpv_cache_options(load->cache_mb, &cache);
    for (size_t i = 0; i < cache.count; i++)
        set_option(p, cache.options[i].name, cache.options[i].value, "[playback] cache_mb");
    /* The config's [mpv] overrides, last. They are the same for every load
     * (the config is read once), so they are applied once per mpv, here. */
    for (size_t i = 0; i < load->option_count; i++)
        set_option(p, load->options[i].name, load->options[i].value, "[mpv]");
    bs_mpv_names_set(&p->user, load->options, load->option_count);
    mpv_request_log_messages(p->mpv, bs_mpv_log_request(bs_log_enabled(BS_LOG_DEBUG)));
    int rc = mpv_initialize(p->mpv);
    if (rc < 0) {
        BS_LOG_E("mpv", "mpv_initialize failed: %s", mpv_error_string(rc));
        mpv_terminate_destroy(p->mpv);
        p->mpv = NULL;
        p->failed = true;
        return false;
    }

    SDL_PropertiesID props = SDL_GetWindowProperties(p->window);
    void *wl = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    void *x11 = wl ? NULL : SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    void *win32 = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL); /* for the log */
    mpv_opengl_init_params gl_init = {.get_proc_address = get_proc_address};
    /* No MPV_RENDER_PARAM_ADVANCED_CONTROL. With it, software decode on an
     * NVIDIA or AMD GL (mpv's direct rendering) gets each frame buffer
     * from this thread through mpv_render_context_update, with no timeout,
     * and render.h then forbids this thread ever waiting on mpv's core.
     * The loop does wait on it (mpv_get_property, the synchronous Windows
     * mode switch, the quit's stop), so the decoder, the core and the loop
     * deadlocked: playback froze at its start, and the stop at quit never
     * ended (winbox, GTX 9xx, 2160p HEVC with no d3d11 decode;
     * reproduced on Linux with a GTX 1650). Without it mpv's waits on the
     * render thread time out, and the cost is a copy per decoded frame. */
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, (void *)MPV_RENDER_API_TYPE_OPENGL},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init},
        {wl ? MPV_RENDER_PARAM_WL_DISPLAY : x11 ? MPV_RENDER_PARAM_X11_DISPLAY : MPV_RENDER_PARAM_INVALID,
         wl ? wl : x11},
        {MPV_RENDER_PARAM_INVALID, NULL},
    };
    int64_t t_render = bs_mono_ns();
    rc = mpv_render_context_create(&p->gl, p->mpv, params);
    t_render = bs_mono_ns() - t_render;
    if (rc < 0) {
        BS_LOG_E("mpv", "mpv_render_context_create failed: %s", mpv_error_string(rc));
        mpv_terminate_destroy(p->mpv);
        p->mpv = NULL;
        p->gl = NULL;
        p->failed = true;
        return false;
    }
    mpv_set_wakeup_callback(p->mpv, on_wakeup, p);
    mpv_render_context_set_update_callback(p->gl, on_update, p);
    mpv_observe_property(p->mpv, OBS_TIME_POS, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(p->mpv, OBS_DURATION, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(p->mpv, OBS_PERCENT_POS, "percent-pos", MPV_FORMAT_DOUBLE);
    p->pause_known = false; /* the value sent on observing is not a change */
    mpv_observe_property(p->mpv, OBS_PAUSE, "pause", MPV_FORMAT_FLAG);
    mpv_observe_property(p->mpv, OBS_CACHE_IDLE, "demuxer-cache-idle", MPV_FORMAT_FLAG);
    mpv_observe_property(p->mpv, OBS_DISPLAY_FPS, "display-fps", MPV_FORMAT_DOUBLE);
    mpv_observe_property(p->mpv, OBS_HWDEC, "hwdec-current", MPV_FORMAT_STRING);
    mpv_observe_property(p->mpv, OBS_CHAPTER_LIST, "chapter-list", MPV_FORMAT_NODE);
    mpv_observe_property(p->mpv, OBS_TRACK_LIST, "track-list", MPV_FORMAT_NODE);
    mpv_observe_property(p->mpv, OBS_AUDIO_OUT, "audio-out-params", MPV_FORMAT_NODE);
    char *version = mpv_get_property_string(p->mpv, "mpv-version");
    unsigned long api = mpv_client_api_version();
    const char *interop_shown = interop                                               ? interop
                                : bs_mpv_names_has(&p->user, "gpu-hwdec-interop") ? "[mpv]"
                                                                                  : "auto";
    BS_LOG_I("mpv", "libmpv %lu.%lu (%s) started in %.1f ms (render context %.1f ms, gpu-hwdec-interop=%s), "
             "render API on %s",
             api >> 16, api & 0xffff, version ? version : "?", (double)(bs_mono_ns() - t0) / 1e6,
             (double)t_render / 1e6, interop_shown,
             wl ? "Wayland" : x11 ? "X11" : win32 ? "Windows (WGL)" : "an unknown display");
    mpv_free(version);
    p->hwdec_now[0] = 0;
    log_cache(p);
    return true;
}

/* ---- Port ------------------------------------------------------------------- */

static void command(bs_mpv_player *p, uint64_t reply, const char **args)
{
    int rc = mpv_command_async(p->mpv, reply, args);
    if (rc < 0)
        BS_LOG_W("mpv", "%s refused: %s", args[0], mpv_error_string(rc));
}

static void set_display_fps(bs_mpv_player *p, double fps)
{
    if (fps <= 0 || bs_mpv_names_has(&p->user, "display-fps-override"))
        return;
    mpv_set_property_async(p->mpv, 0, "display-fps-override", MPV_FORMAT_DOUBLE, &fps);
}

static int port_load(void *self, const bs_player_load *load)
{
    bs_mpv_player *p = self;
    if (p->mpv && bs_mpv_stop_stuck(&p->stop, now_ns()))
        abandon(p, "at a new load", NULL);
    if (!start_mpv(p, load))
        return -1;
    if (p->release_on && !p->sink)
        p->sink = bs_audio_sink_create(on_sink_done, p); /* connected on the first Play (ticket 52c) */
    bs_mpv_last_error_reset(&p->last_error);
    hdr_reset(p); /* the last file's; this one's is decided at its first frame */
    p->hdr_allowed = load->hdr_allowed;
    /* display-fps-override comes from the core once the hold is over
     * (core/playback_switch.c), at the rate the display has then. */
    char start[32];
    snprintf(start, sizeof start, "%.3f", load->start_s > 0 ? load->start_s : 0.0);
    const char *pause = load->paused ? "yes" : "no";
    /* Requests are handled in order, so these hold for the loadfile. */
    mpv_set_property_async(p->mpv, 0, "pause", MPV_FORMAT_STRING, &pause);
    mpv_set_property_async(p->mpv, 0, "start", MPV_FORMAT_STRING, &(const char *){start});
    const char *args[] = {"loadfile", load->path, "replace", NULL};
    int rc = mpv_command_async(p->mpv, LOAD_REPLY_BASE + load->id, args);
    if (rc < 0) {
        BS_LOG_E("mpv", "loadfile refused: %s", mpv_error_string(rc));
        return -1;
    }
    bs_mpv_files_loaded(&p->files, load->id); /* an earlier file is let go */
    p->audio_started = false;
    bs_hdmi_audio_cancel(&p->hdmi);
    return 0;
}

static void port_set_pause(void *self, bool paused)
{
    bs_mpv_player *p = self;
    if (!p->mpv)
        return;
    const char *v = paused ? "yes" : "no";
    mpv_set_property_async(p->mpv, 0, "pause", MPV_FORMAT_STRING, &v);
    /* The HDMI audio line, a little after each Play (a switch again's
     * too), from the drain (ticket 261). Paused first: not taken. */
    if (!paused && bs_mpv_files_current(&p->files))
        bs_hdmi_audio_arm(&p->hdmi, now_ns());
    else if (paused)
        bs_hdmi_audio_cancel(&p->hdmi);
    if (!paused && !p->audio_started && bs_mpv_files_current(&p->files)) {
        /* Audio starts (the hold is over): did the sink's ELD change since
         * the AO opened, a switch's link retrain in between? (ticket 52) */
        p->audio_started = true;
        char eld[sizeof p->eld];
        if (bs_hdmi_eld_describe(eld, sizeof eld) && strcmp(eld, p->eld) != 0)
            BS_LOG_I("mpv", "audio starts; the HDMI ELD changed since the audio output opened: %s", eld);
    }
}

static void port_seek(void *self, double position_s, bool exact)
{
    bs_mpv_player *p = self;
    if (!p->mpv)
        return;
    char pos[32];
    snprintf(pos, sizeof pos, "%.3f", position_s);
    const char *args[] = {"seek", pos, exact ? "absolute+exact" : "absolute+keyframes", NULL};
    command(p, 0, args);
}

static void set_track(bs_mpv_player *p, const char *name, int64_t id)
{
    if (!p->mpv)
        return;
    char v[32];
    if (id > 0)
        snprintf(v, sizeof v, "%lld", (long long)id);
    else
        snprintf(v, sizeof v, "no");
    mpv_set_property_async(p->mpv, 0, name, MPV_FORMAT_STRING, &(const char *){v});
}

static void port_set_audio(void *self, int64_t id) { set_track(self, "aid", id); }
static void port_set_sub(void *self, int64_t id) { set_track(self, "sid", id); }

static void port_stop(void *self)
{
    bs_mpv_player *p = self;
    if (!p->mpv)
        return;
    /* Nothing more of this file reaches the core. */
    bs_hdmi_audio_cancel(&p->hdmi);
    hdr_reset(p);
    uint64_t load = bs_mpv_files_stopped(&p->files);
    if (!load && p->stop.pending_count)
        load = p->stop.pending[p->stop.pending_count - 1].load_id; /* no new file: the last stop again */
    const char *args[] = {"stop", NULL};
    command(p, 0, args);
    /* Until its end-file, or a probe finds no file to end: mpv_stop.h. */
    uint64_t probe = bs_mpv_stop_sent(&p->stop, load, now_ns());
    mpv_get_property_async(p->mpv, PROBE_REPLY_BASE + probe, "path", MPV_FORMAT_STRING);
}

static void port_set_hdr_allowed(void *self, bool allowed)
{
    bs_mpv_player *p = self;
    if (p->hdr_allowed == allowed)
        return;
    p->hdr_allowed = allowed;
    hdr_reapply(p, allowed ? "HDR allowed for this title" : "HDR off for this title");
}

/* The Info Panel: every stats_props get, asynchronously; the answers come
 * through bs_mpv_player_drain (stats_replied). One batch at a time. */
static void port_request_stats(void *self)
{
    bs_mpv_player *p = self;
    uint64_t file = p->mpv ? bs_mpv_files_current(&p->files) : 0;
    if (!file || p->stats_out)
        return;
    p->stats_out = true;
    p->stats_file = file;
    for (int i = 0; i < STATS_COUNT; i++) {
        p->stats[i].ok = false;
        mpv_get_property_async(p->mpv, STATS_REPLY_BASE + (uint64_t)i, stats_props[i].name, stats_props[i].format);
    }
}

static void port_fps(void *self, double fps)
{
    bs_mpv_player *p = self;
    if (p->mpv)
        set_display_fps(p, fps);
}

/* Ticket 52, off by default: BIGSCREEN_EXP_AUDIO_AFTER_HOLD=1 has the core
 * ask no display mode change until AUDIO_RELEASE_MS after audio last
 * played (WirePlumber suspends an idle sink, closing the HDMI PCM, after
 * 5 s); a number above 1 is that wait in ms. */
#define AUDIO_RELEASE_MS 6000

static int audio_release_from_env(void)
{
    const char *v = bs_switch_text("BIGSCREEN_EXP_AUDIO_AFTER_HOLD");
    if (!v)
        return 0;
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (end == v || *end || n <= 0)
        return 0;
    return n == 1 ? AUDIO_RELEASE_MS : n > 60000 ? 60000 : (int)n;
}

/* ---- Closing the audio device (ticket 52c) ---------------------------------- */

/* On the sink's thread: hand the answer to the loop's (drain). */
static void on_sink_done(void *ctx, const bs_audio_sink_result *result)
{
    bs_mpv_player *p = ctx;
    p->release_result = *result;
    atomic_store(&p->release_done, true);
    on_wakeup(p);
}

/* The AO has closed, or mpv is paused (its stream corked): the sink can
 * close the device now. */
static void release_if_quiet(bs_mpv_player *p)
{
    if (!p->release_wanted || (p->mpv && p->ao_open && !p->paused))
        return;
    p->release_wanted = false;
    p->release_running = true;
    BS_LOG_D("mpv", "audio output %s after %.1f ms: suspending the idle sinks", p->ao_open ? "paused" : "closed",
             (double)(bs_mono_ns() - p->release_wanted_ns) / 1e6);
    bs_audio_sink_release(p->sink);
}

static void start_release(bs_mpv_player *p)
{
    if (!p->sink)
        p->sink = bs_audio_sink_create(on_sink_done, p); /* no load since the start */
    p->release_wanted_ns = bs_mono_ns();
    if (!p->sink) {
        /* Answered "couldn't" in the next drain. */
        p->release_running = true;
        p->release_result = (bs_audio_sink_result){.closed = false};
        snprintf(p->release_result.note, sizeof p->release_result.note, "no connection to the sound server");
        atomic_store(&p->release_done, true);
        on_wakeup(p);
        return;
    }
    p->release_wanted = true;
    release_if_quiet(p);
}

static void port_release_audio(void *self)
{
    bs_mpv_player *p = self;
    if (p->release_running) {
        /* The core asks again only once it has stopped waiting for the
         * last answer (its cap), and audio may have played since that
         * release was made: its answer would be stale. It is dropped when
         * it comes, and the sink asked afresh (one answer, to this ask). */
        p->release_again = true;
        return;
    }
    start_release(p);
}

/* The sink's answer, as BS_PLAYER_AUDIO_RELEASED. */
static bool deliver_release(bs_mpv_player *p, void (*deliver)(void *ctx, const bs_player_event *event), void *ctx)
{
    if (!atomic_exchange(&p->release_done, false))
        return false;
    p->release_running = false;
    if (p->release_again) {
        p->release_again = false;
        BS_LOG_D("mpv", "an audio release asked before the last ask answered (%s): asking the sink again",
                 p->release_result.closed ? "closed" : "couldn't");
        start_release(p);
        return deliver_release(p, deliver, ctx); /* answered at once (no sink), else in a later drain */
    }
    const bs_audio_sink_result *r = &p->release_result;
    if (r->closed)
        BS_LOG_I("mpv", "audio device closed %.1f ms after release was asked (sink %.1f ms): %s",
                 (double)(bs_mono_ns() - p->release_wanted_ns) / 1e6, r->ms, r->note);
    else
        BS_LOG_W("mpv", "couldn't close the audio device: %s", r->note);
    deliver(ctx, &(bs_player_event){.kind = BS_PLAYER_AUDIO_RELEASED, .number = r->closed ? 1 : 0});
    return true;
}

bs_mpv_player *bs_mpv_player_create(const char *font_dir, const char *hwdec)
{
    bs_mpv_player *p = bs_xcalloc(1, sizeof *p);
    p->font_dir = font_dir ? bs_xstrdup(font_dir) : NULL;
    p->hwdec = bs_xstrdup(hwdec);
    p->desktop_hdr_said = -1;
    p->port = (bs_player_port){
        .self = p,
        .load = port_load,
        .set_pause = port_set_pause,
        .seek = port_seek,
        .set_audio_track = port_set_audio,
        .set_subtitle_track = port_set_sub,
        .stop = port_stop,
        .set_display_fps_override = port_fps,
        .set_hdr_allowed = port_set_hdr_allowed,
        .request_stats = port_request_stats,
        .audio_release_ms = audio_release_from_env(),
    };
    if (p->port.audio_release_ms) {
        /* Not on Windows or without libpulse (audio_sink_none.c): the timer alone. */
        p->release_on = bs_audio_sink_available();
        if (p->release_on)
            p->port.release_audio = port_release_audio;
        BS_LOG_I("mpv", "BIGSCREEN_EXP_AUDIO_AFTER_HOLD: display mode changes wait %suntil %d ms after audio last played",
                 p->release_on ? "for the idle sinks to be suspended (on pipewire-pulse), else " : "",
                 p->port.audio_release_ms);
    }
    return p;
}

void bs_mpv_player_destroy(bs_mpv_player *p)
{
    if (!p)
        return;
    bs_mpv_player_detach(p);
    bs_audio_sink_destroy(p->sink);
    bs_mpv_names_free(&p->user);
    free(p->font_dir);
    free(p->hwdec);
    free(p);
}

const bs_player_port *bs_mpv_player_port(bs_mpv_player *p) { return &p->port; }

void bs_mpv_player_preload(bs_mpv_player *p)
{
    if (p && !p->mpv && !p->failed)
        bs_mpv_lazy_preload();
}

void bs_mpv_player_attach(bs_mpv_player *p, SDL_Window *window)
{
    p->window = window;
    bs_mpv_stop_attach(&p->stop);
}

/* A stop's file probe answered: true when it ends the stop (mpv_stop.h). */
static bool probe_answer(bs_mpv_player *p, const mpv_event *ev)
{
    if (ev->reply_userdata <= PROBE_REPLY_BASE || ev->reply_userdata >= LOAD_REPLY_BASE)
        return false;
    bool no_file = ev->error == MPV_ERROR_PROPERTY_UNAVAILABLE;
    if (!bs_mpv_stop_probe_answer(&p->stop, ev->reply_userdata - PROBE_REPLY_BASE, no_file, now_ns()))
        return false;
    BS_LOG_D("mpv", "the stop found no file in mpv (nothing to end) after %.1f ms",
             (double)(now_ns() - p->stop.stop_ns) / 1e6);
    return true;
}

/* A loadfile's reply (MPV_EVENT_COMMAND_REPLY with a load's reply id):
 * the file's playlist entry, from the result map (client API 1.102 and
 * later), or its refusal. Returns the load id the core must be told of a
 * refusal under, else 0. */
static uint64_t load_replied(bs_mpv_player *p, const mpv_event *ev)
{
    uint64_t id = ev->reply_userdata - LOAD_REPLY_BASE;
    bool ok = ev->error >= 0;
    int64_t entry = 0;
    const mpv_event_command *cmd = ev->data;
    if (ok && cmd && cmd->result.format == MPV_FORMAT_NODE_MAP) {
        const mpv_node_list *l = cmd->result.u.list;
        for (int i = 0; i < l->num; i++)
            if (strcmp(l->keys[i], "playlist_entry_id") == 0 && l->values[i].format == MPV_FORMAT_INT64)
                entry = l->values[i].u.int64;
    }
    if (ok && !entry && !p->entry_warned) {
        p->entry_warned = true;
        BS_LOG_W("mpv", "loadfile's reply has no playlist entry (an old libmpv?): the next file to start is taken "
                        "as that load's");
    }
    return bs_mpv_files_load_reply(&p->files, id, ok, entry);
}

/* mpv's queue for the wait at quit (mpv_stop.h); mpv's log lines are
 * still logged, so a slow stop says what mpv was doing. Each event is
 * named for the tally (a property's name included), and logged once the
 * stop is BS_MPV_STOP_TRACE_NS old, so a slow teardown's sequence shows. */
static bs_mpv_stop_event quit_next(void *self, double timeout_s, const char **name, uint64_t *load_id)
{
    bs_mpv_player *p = self;
    mpv_event *ev = mpv_wait_event(p->mpv, timeout_s);
    if (ev->event_id == MPV_EVENT_NONE)
        return BS_MPV_STOP_EV_NONE;
    if (ev->event_id == MPV_EVENT_PROPERTY_CHANGE || ev->event_id == MPV_EVENT_GET_PROPERTY_REPLY) {
        const mpv_event_property *prop = ev->data;
        snprintf(p->quit_name, sizeof p->quit_name, "%s(%s)", mpv_event_name(ev->event_id),
                 prop && prop->name ? prop->name : "?");
        *name = p->quit_name;
    } else {
        *name = mpv_event_name(ev->event_id);
    }
    int64_t age = now_ns() - p->stop.stop_ns;
    if (age >= BS_MPV_STOP_TRACE_NS)
        BS_LOG_D("mpv", "at quit, %.2f s after the stop: %s", (double)age / 1e9, *name);
    switch (ev->event_id) {
    case MPV_EVENT_END_FILE: /* whose: the wait ends that load's stop only */
        bs_mpv_files_end(&p->files, ((mpv_event_end_file *)ev->data)->playlist_entry_id, load_id);
        return BS_MPV_STOP_EV_END_FILE;
    case MPV_EVENT_COMMAND_REPLY: /* a loadfile's entry, so its END_FILE is known */
        if (ev->reply_userdata > LOAD_REPLY_BASE)
            load_replied(p, ev);
        return BS_MPV_STOP_EV_OTHER;
    case MPV_EVENT_START_FILE:
        bs_mpv_files_start(&p->files, ((mpv_event_start_file *)ev->data)->playlist_entry_id);
        return BS_MPV_STOP_EV_OTHER;
    case MPV_EVENT_LOG_MESSAGE: {
        const mpv_event_log_message *m = ev->data;
        bs_mpv_stop_quit_log(&p->stop, m->prefix, m->text);
        log_message(p, m);
        return BS_MPV_STOP_EV_OTHER;
    }
    case MPV_EVENT_GET_PROPERTY_REPLY:
        return probe_answer(p, ev) ? BS_MPV_STOP_EV_NO_FILE : BS_MPV_STOP_EV_OTHER;
    default:
        return BS_MPV_STOP_EV_OTHER;
    }
}

static int64_t quit_now(void *self)
{
    (void)self;
    return now_ns();
}

void bs_mpv_player_detach(bs_mpv_player *p)
{
    /* The loop's end and the Player's destroy both detach: once. */
    if (!bs_mpv_stop_detach(&p->stop))
        return;
    if (p->mpv && bs_mpv_files_active(&p->files))
        port_stop(p);
    /* A stop still unanswered: read mpv's queue until it ends the file or
     * runs out of time (2 s observed; mpv_stop.h), else leave that mpv
     * behind (mpv_terminate_destroy would wait on it, and bigscreen could
     * never quit). */
    if (p->mpv && p->stop.stopping) {
        bs_mpv_stop_wait_result wait =
            bs_mpv_stop_wait(&p->stop, &(bs_mpv_stop_queue){.self = p, .next = quit_next, .now_ns = quit_now});
        if (wait.stuck)
            abandon(p, "at quit", &wait);
        else if (bs_log_enabled(BS_LOG_DEBUG)) {
            char what[512];
            bs_mpv_stop_tally_text(&p->stop.quit, p->stop.stop_ns, what, sizeof what);
            BS_LOG_D("mpv", "the stop ended %.1f ms after it was sent (%.1f ms read at quit, %zu events%s%s)",
                     (double)(now_ns() - p->stop.stop_ns) / 1e6, (double)wait.listened_ns / 1e6, wait.events,
                     what[0] ? ": " : "", what);
        }
    }
    char summary[4096];
    if (bs_mpv_stop_summary(&p->stop, now_ns(), summary, sizeof summary))
        BS_LOG_W("mpv", "%s", summary);
    if (p->gl) {
        mpv_render_context_free(p->gl); /* needs the GL context current */
        p->gl = NULL;
    }
    if (p->mpv) {
        mpv_terminate_destroy(p->mpv);
        p->mpv = NULL;
    }
    flush_repeats(p);
    p->hdr_file = false;
    p->hdr_out = BS_HDR_OUT_SDR;
    p->mpv_pq = false;
    bs_hdr_surface_destroy(p->hdr_surface);
    p->hdr_surface = NULL;
    p->hdr_tried = false;
    p->window = NULL;
    bs_mpv_files_reset(&p->files);
    p->ao_open = false;
    p->stats_out = false;
}

void bs_mpv_player_set_wake(bs_mpv_player *p, void (*wake)(void)) { atomic_store(&p->wake, wake); }

void bs_mpv_player_set_fb_bits(bs_mpv_player *p, int bits) { p->fb_bits = bits; }

/* ---- The loop's side ---------------------------------------------------------- */

void bs_mpv_player_set_subtitle_pos(bs_mpv_player *p, int percent)
{
    char value[16];
    snprintf(value, sizeof value, "%d", percent);
    if (p->mpv)
        set_property(p, "sub-pos", value);
}

/* The first-frame line, once both the frame and this file's hwdec-current
 * are in (ticket 66 and the TV reports read hwdec from this line). */
static void log_first_frame(bs_mpv_player *p, const char *hwdec)
{
    if (!p->first_frame_pending)
        return;
    p->first_frame_pending = false;
    BS_LOG_I("mpv", "%s, hwdec-current=%s, %s", p->first_frame_head, hwdec, p->first_frame_tail);
}

/* ---- HDR output (.scratch/hdr-output, hdr_rules.h) ---------------------------- */

/* The window's output is in HDR (Plasma's HDR switch), as SDL reads it
 * from the compositor; BIGSCREEN_EXP_HDR_DESKTOP=1/0 says so instead (dev:
 * a nested KWin has no HDR output). */
static bool desktop_hdr(const bs_mpv_player *p)
{
    int forced = bs_switch_auto("BIGSCREEN_EXP_HDR_DESKTOP");
    if (forced >= 0)
        return forced == 1;
    return SDL_GetBooleanProperty(SDL_GetWindowProperties(p->window), SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
}

/* The surface tag, made the first time an HDR file could use it: a
 * 10-bit framebuffer (loop.c asks for one on Wayland) and a compositor
 * that takes PQ/BT.2020. */
static bool hdr_platform(bs_mpv_player *p)
{
    if (!p->hdr_tried && p->window) {
        p->hdr_tried = true;
        if (p->fb_bits < 10)
            BS_LOG_I("hdr", "HDR output: the window's framebuffer has %d bits a channel, not 10; HDR films are "
                     "tone-mapped to SDR", p->fb_bits);
        else
            p->hdr_surface = bs_hdr_surface_create(p->window); /* logs whether it can */
    }
    return p->hdr_surface != NULL && !p->compose_failed;
}

/* target-trc, last, after the settings that go with it: its reply says
 * mpv renders by all of them. Not when [mpv] sets it (then the decision is
 * never HDR10). */
static void set_target_trc(bs_mpv_player *p, bool pq)
{
    if (bs_mpv_names_has(&p->user, "target-trc"))
        return;
    const char *v = pq ? "pq" : "auto";
    p->target_sent++;
    mpv_set_property_async(p->mpv, TARGET_REPLY_BASE + (pq ? TARGET_PQ_FLAG : 0) + p->target_sent, "target-trc",
                           MPV_FORMAT_STRING, &v);
}

/* mpv's answer to a target-trc set: the latest one says what it renders. */
static void target_replied(bs_mpv_player *p, const mpv_event *ev)
{
    uint64_t n = ev->reply_userdata - TARGET_REPLY_BASE;
    bool pq = (n & TARGET_PQ_FLAG) != 0;
    if ((n & ~TARGET_PQ_FLAG) != p->target_sent)
        return; /* overtaken by a later set */
    if (ev->error < 0) {
        BS_LOG_W("hdr", "mpv refused target-trc=%s: %s", pq ? "pq" : "auto", mpv_error_string(ev->error));
        return;
    }
    p->mpv_pq = pq;
}

/* What should go out for the current file, and why not HDR10 ("" if it is). */
static bs_hdr_out hdr_decide(bs_mpv_player *p, const char **why)
{
    bool source = bs_hdr_source(p->transfer);
    bs_hdr_inputs in = {
        .allowed = p->hdr_allowed,
        .platform = source && hdr_platform(p),
        .desktop_hdr = desktop_hdr(p),
        .transfer = p->transfer,
        .user_target = bs_mpv_names_has(&p->user, "target-trc") || bs_mpv_names_has(&p->user, "target-prim"),
    };
    bs_hdr_out out = bs_hdr_decide(&in, why);
    p->hdr_why = *why;
    return out;
}

/* Applies a decision: mpv's target and tone mapping, and the surface's
 * description (the tag itself follows the frames: bs_mpv_player_hdr_shown). */
static void hdr_send(bs_mpv_player *p, bs_hdr_out out)
{
    bool hdr10 = out == BS_HDR_OUT_HDR10;
    /* 2160p HDR on an SDR output: the cheap clip tone mapping. In HDR10
     * the GL renderer can't reshape Dolby Vision either: profiles 7 and 8
     * play their HDR10 base layer. Reset for everything else, since the
     * last file may have been HDR. */
    bool clip = !hdr10 && p->uhd && bs_hdr_source(p->transfer);
    set_property(p, "vf", clip || hdr10 ? "format:dolbyvision=no" : "");
    set_property(p, "tone-mapping", clip ? "clip" : "auto");
    set_property(p, "gamut-mapping-mode", clip ? "clip" : "auto");
    if (hdr10)
        bs_hdr_surface_describe(p->hdr_surface, &p->meta); /* before mpv renders PQ */
    set_property(p, "target-prim", hdr10 ? "bt.2020" : "auto");
    set_target_trc(p, hdr10);
    p->hdr_out = out;
}

/* The overlay's HDR item: an HDR file that could go out as HDR10 here,
 * whatever the title's choice and the desktop's state are now. */
static bool hdr_offer(bs_mpv_player *p)
{
    return bs_hdr_source(p->transfer) && hdr_platform(p) && !bs_mpv_names_has(&p->user, "target-trc") &&
           !bs_mpv_names_has(&p->user, "target-prim");
}

/* The file is over (stopped, ended, replaced): back to SDR. */
static void hdr_reset(bs_mpv_player *p)
{
    p->hdr_file = false;
    if (p->hdr_out != BS_HDR_OUT_HDR10)
        return;
    p->hdr_out = BS_HDR_OUT_SDR;
    if (p->mpv) {
        set_property(p, "target-prim", "auto");
        set_target_trc(p, false); /* frames are SDR again once mpv says so */
    }
}

/* A change while the file plays (the desktop's HDR, the overlay's choice). */
static void hdr_reapply(bs_mpv_player *p, const char *what)
{
    if (!p->hdr_file || !p->mpv || !bs_hdr_source(p->transfer))
        return;
    const char *why = "";
    bs_hdr_out out = hdr_decide(p, &why);
    if (out == p->hdr_out)
        return; /* nothing changes: nothing sent */
    hdr_send(p, out);
    BS_LOG_I("hdr", "%s: now %s%s%s%s", what, out == BS_HDR_OUT_HDR10 ? "HDR10 out" : "SDR out", *why ? " (" : "",
             why, *why ? ")" : "");
}

static double get_double(bs_mpv_player *p, const char *name)
{
    double v = NAN;
    if (mpv_get_property(p->mpv, name, MPV_FORMAT_DOUBLE, &v) < 0)
        return NAN;
    return v;
}

/* The file's mastering luminance and light levels (video-params). mpv
 * gives no mastering primaries (only the container's, bt.2020), so those
 * are hdr_rules.h's P3-D65, as most HDR10 masters. */
static void read_hdr_meta(bs_mpv_player *p)
{
    p->raw_max_luma = get_double(p, "video-params/max-luma");
    bs_hdr_meta_from_mpv(NULL, get_double(p, "video-params/min-luma"), p->raw_max_luma,
                         get_double(p, "video-params/max-cll"), get_double(p, "video-params/max-fall"), &p->meta);
}

/* Once the first frame is decoded (still paused): the per-file settings
 * that depend on the video. */
static int configure_for_video(bs_mpv_player *p)
{
    int64_t height = 0;
    mpv_get_property(p->mpv, "video-params/h", MPV_FORMAT_INT64, &height);
    char *gamma = mpv_get_property_string(p->mpv, "video-params/gamma");
    snprintf(p->transfer, sizeof p->transfer, "%s", gamma ? gamma : "");
    bool hdr = bs_hdr_source(p->transfer);
    p->uhd = height > 1080;
    /* Smooth at 60 Hz on linuxbox: resample up to 1080p, audio above
     * (wayfinder 07). */
    set_property(p, "video-sync", p->uhd ? "audio" : "display-resample");
    if (hdr)
        read_hdr_meta(p);
    p->hdr_file = true;
    const char *why = "";
    hdr_send(p, hdr_decide(p, &why));
    bool hdr10 = p->hdr_out == BS_HDR_OUT_HDR10;
    char hdr_note[128] = "";
    char assumed[48] = "";
    if (p->meta.lum_assumed) /* the default: mpv gave no mastering peak that fits */
        snprintf(assumed, sizeof assumed, " assumed, mpv gave %g", p->raw_max_luma);
    if (hdr10 && p->meta.max_cll)
        snprintf(hdr_note, sizeof hdr_note, ", HDR10 out (mastering %u cd/m²%s, MaxCLL %u)", p->meta.max_lum,
                 assumed, p->meta.max_cll);
    else if (hdr10)
        snprintf(hdr_note, sizeof hdr_note, ", HDR10 out (mastering %u cd/m²%s)", p->meta.max_lum, assumed);
    else if (hdr)
        snprintf(hdr_note, sizeof hdr_note, "%s (%s)", p->uhd ? ", HDR clipped to SDR" : ", HDR tone-mapped to SDR",
                 why);
    snprintf(p->first_frame_head, sizeof p->first_frame_head, "first frame: %lldp, transfer %s", (long long)height,
             gamma ? gamma : "?");
    snprintf(p->first_frame_tail, sizeof p->first_frame_tail, "video-sync=%s%s", p->uhd ? "audio" : "display-resample",
             hdr_note);
    p->first_frame_pending = true;
    if (p->hwdec_now[0])
        log_first_frame(p, p->hwdec_now);
    mpv_free(gamma);
    return (int)height;
}

/* The content's frame rate for the Display Mode Switcher: the container's,
 * else mpv's estimate from the decoded frames; 0 if neither is known. */
static double content_fps(bs_mpv_player *p)
{
    double fps = 0;
    if (mpv_get_property(p->mpv, "container-fps", MPV_FORMAT_DOUBLE, &fps) < 0 || !(fps > 0)) {
        fps = 0;
        if (mpv_get_property(p->mpv, "estimated-vf-fps", MPV_FORMAT_DOUBLE, &fps) < 0 || !(fps > 0))
            fps = 0;
    }
    BS_LOG_I("mpv", "frame rate %.3f fps", fps);
    return fps;
}

static bs_player_end_reason end_reason(mpv_end_file_reason r)
{
    switch (r) {
    case MPV_END_FILE_REASON_EOF:
        return BS_PLAYER_END_EOF;
    case MPV_END_FILE_REASON_STOP:
        return BS_PLAYER_END_STOP;
    case MPV_END_FILE_REASON_ERROR:
        return BS_PLAYER_END_ERROR;
    default:
        return BS_PLAYER_END_OTHER;
    }
}

static void log_repeats(const bs_log_repeat_report *r)
{
    if (r->count)
        bs_log((bs_log_level)r->level, "mpv", "%s (repeated %zu more time%s)", r->line, r->count,
               r->count == 1 ? "" : "s");
}

static void flush_repeats(bs_mpv_player *p)
{
    bs_log_repeat_report r;
    if (bs_log_repeat_flush(&p->repeat, &r))
        log_repeats(&r);
}

static void log_message(bs_mpv_player *p, const mpv_event_log_message *m)
{
    size_t n = strlen(m->text);
    while (n && m->text[n - 1] == '\n')
        n--;
    /* Ticket 21: what a failure is classified by (an end-file's detail). */
    bs_mpv_last_error_feed(&p->last_error,
                           m->log_level <= MPV_LOG_LEVEL_ERROR  ? BS_MPV_LINE_ERROR
                           : m->log_level <= MPV_LOG_LEVEL_WARN ? BS_MPV_LINE_WARN
                                                                : BS_MPV_LINE_OTHER,
                           m->prefix, m->text, n, now_ns());
    bs_log_level level = m->log_level <= MPV_LOG_LEVEL_ERROR ? BS_LOG_ERROR
                         : m->log_level <= MPV_LOG_LEVEL_WARN ? BS_LOG_WARN
                                                              : BS_LOG_DEBUG;
    if (!bs_log_enabled(level))
        return; /* dropped anyway: doesn't break a run */
    char line[BS_LOG_REPEAT_LINE];
    int len = snprintf(line, sizeof line, "[%s] %.*s", m->prefix, (int)n, m->text);
    if (len < 0 || (size_t)len >= sizeof line) {
        bs_log(level, "mpv", "[%s] %.*s", m->prefix, (int)n, m->text); /* too long to collapse */
        return;
    }
    bs_log_repeat_report r;
    bool show = bs_log_repeat_feed(&p->repeat, (int)level, line, bs_mono_ns(), &r);
    log_repeats(&r);
    if (show)
        bs_log(level, "mpv", "%s", line);
}

/* chapter-list as a node: an array of maps with "time" and "title". */
static void deliver_chapters(const mpv_node *list, uint64_t load_id,
                             void (*deliver)(void *ctx, const bs_player_event *event), void *ctx)
{
    int n = list->format == MPV_FORMAT_NODE_ARRAY ? list->u.list->num : 0;
    bs_player_chapter *chapters = n > 0 ? bs_xcalloc((size_t)n, sizeof *chapters) : NULL;
    size_t count = 0;
    for (int i = 0; i < n; i++) {
        const mpv_node *entry = &list->u.list->values[i];
        if (entry->format != MPV_FORMAT_NODE_MAP)
            continue;
        bs_player_chapter c = {0};
        bool timed = false;
        for (int k = 0; k < entry->u.list->num; k++) {
            const char *key = entry->u.list->keys[k];
            const mpv_node *v = &entry->u.list->values[k];
            if (strcmp(key, "time") == 0 && v->format == MPV_FORMAT_DOUBLE) {
                c.start_s = v->u.double_;
                timed = true;
            } else if (strcmp(key, "time") == 0 && v->format == MPV_FORMAT_INT64) {
                c.start_s = (double)v->u.int64;
                timed = true;
            } else if (strcmp(key, "title") == 0 && v->format == MPV_FORMAT_STRING) {
                c.title = v->u.string;
            }
        }
        if (timed)
            chapters[count++] = c;
    }
    BS_LOG_D("mpv", "chapter-list: %zu chapters", count);
    deliver(ctx, &(bs_player_event){.kind = BS_PLAYER_CHAPTER_LIST, .chapters = chapters, .chapter_count = count,
                                    .load_id = load_id});
    free(chapters);
}

/* track-list as a node: an array of maps ("id", "type", "lang", "title",
 * "codec", "codec-profile", "demux-channel-count", "default", "forced",
 * "external", "hearing-impaired", "selected"). Video tracks are left out. */
static void deliver_tracks(const mpv_node *list, uint64_t load_id,
                           void (*deliver)(void *ctx, const bs_player_event *event), void *ctx)
{
    int n = list->format == MPV_FORMAT_NODE_ARRAY ? list->u.list->num : 0;
    bs_player_track *tracks = n > 0 ? bs_xcalloc((size_t)n, sizeof *tracks) : NULL;
    size_t count = 0;
    for (int i = 0; i < n; i++) {
        const mpv_node *entry = &list->u.list->values[i];
        if (entry->format != MPV_FORMAT_NODE_MAP)
            continue;
        bs_player_track t = {0};
        bool wanted = false;
        for (int k = 0; k < entry->u.list->num; k++) {
            const char *key = entry->u.list->keys[k];
            const mpv_node *v = &entry->u.list->values[k];
            bool str = v->format == MPV_FORMAT_STRING;
            bool flag = v->format == MPV_FORMAT_FLAG && v->u.flag;
            if (strcmp(key, "type") == 0 && str) {
                t.audio = strcmp(v->u.string, "audio") == 0;
                wanted = t.audio || strcmp(v->u.string, "sub") == 0;
            } else if (strcmp(key, "id") == 0 && v->format == MPV_FORMAT_INT64) {
                t.id = v->u.int64;
            } else if (strcmp(key, "lang") == 0 && str) {
                t.lang = v->u.string;
            } else if (strcmp(key, "title") == 0 && str) {
                t.title = v->u.string;
            } else if (strcmp(key, "codec") == 0 && str) {
                t.codec = v->u.string;
            } else if (strcmp(key, "codec-profile") == 0 && str) {
                t.codec_profile = v->u.string;
            } else if (strcmp(key, "demux-channel-count") == 0 && v->format == MPV_FORMAT_INT64) {
                t.channels = (int)v->u.int64;
            } else if (strcmp(key, "default") == 0) {
                t.is_default = flag;
            } else if (strcmp(key, "forced") == 0) {
                t.forced = flag;
            } else if (strcmp(key, "external") == 0) {
                t.external = flag;
            } else if (strcmp(key, "hearing-impaired") == 0) {
                t.hearing_impaired = flag;
            } else if (strcmp(key, "selected") == 0) {
                t.selected = flag;
            }
        }
        if (wanted)
            tracks[count++] = t;
    }
    BS_LOG_D("mpv", "track-list: %zu audio and subtitle tracks", count);
    deliver(ctx, &(bs_player_event){.kind = BS_PLAYER_TRACK_LIST, .tracks = tracks, .track_count = count,
                                    .load_id = load_id});
    free(tracks);
}

/* The audio output as mpv opened it (ticket 52): the driver, the layout
 * it sends (audio-out-params), the decoder's layout, and on Linux what
 * each HDMI sink's ELD says it has. A sink's speaker allocation or LPCM
 * channels changing between films would show here. The layout sent comes
 * with the AO-open event; the driver and the decoder's layout are asked
 * for asynchronously, and the line is logged when the second answers
 * (replies come in request order). The ELD is read now, where
 * port_set_pause compares against it. */
static void audio_out_opened(bs_mpv_player *p, const mpv_node *params)
{
    char rate[32] = "?", channels[32] = "?", count[32] = "?", format[32] = "?";
    if (params->format == MPV_FORMAT_NODE_MAP) {
        for (int i = 0; i < params->u.list->num; i++) {
            const char *k = params->u.list->keys[i];
            const mpv_node *v = &params->u.list->values[i];
            char *dst = strcmp(k, "samplerate") == 0      ? rate
                        : strcmp(k, "channels") == 0      ? channels
                        : strcmp(k, "channel-count") == 0 ? count
                        : strcmp(k, "format") == 0        ? format
                                                          : NULL;
            if (!dst)
                continue;
            if (v->format == MPV_FORMAT_INT64)
                snprintf(dst, sizeof rate, "%lld", (long long)v->u.int64);
            else if (v->format == MPV_FORMAT_STRING)
                snprintf(dst, sizeof rate, "%s", v->u.string);
        }
    }
    snprintf(p->ao_params, sizeof p->ao_params, "%s Hz %s (%s ch, %s)", rate, channels, count, format);
    snprintf(p->ao_layout, sizeof p->ao_layout, "%s (%s ch)", channels, count);
    snprintf(p->ao_name, sizeof p->ao_name, "?");
    if (!bs_hdmi_eld_describe(p->eld, sizeof p->eld))
        snprintf(p->eld, sizeof p->eld, "none read");
    mpv_get_property_async(p->mpv, GET_CURRENT_AO, "current-ao", MPV_FORMAT_STRING);
    mpv_get_property_async(p->mpv, GET_AUDIO_CHANNELS, "audio-params/channels", MPV_FORMAT_STRING);
}

/* Ticket 261: the HDMI audio line once it is due (armed at Play), on
 * Linux; logged the first time and then only when it differs from the
 * last one, the switch count aside (hdmi_audio.h). PipeWire opens the ALSA
 * PCM only once the sound flows, so it isn't read at the Play itself. */
static void log_hdmi_audio(bs_mpv_player *p)
{
    char line[1100];
    if (bs_hdmi_audio_poll(&p->hdmi, bs_hdmi_audio_os_reader(), now_ns(), p->ao_open ? p->ao_layout : NULL,
                           bs_refresh_count_since_boot(), line, sizeof line))
        BS_LOG_I("mpv", "HDMI audio: %s", line);
}

/* A string get's value, or "?". */
static const char *reply_string(const mpv_event *ev)
{
    const mpv_event_property *prop = ev->data;
    return ev->error >= 0 && prop && prop->format == MPV_FORMAT_STRING && *(char **)prop->data
               ? *(char **)prop->data
               : "?";
}

#define CACHE_LOG_NS 10000000000LL /* the demuxer cache debug line's period */

/* Debug level only, every 10 s of playback: how full mpv's demuxer cache is
 * (ticket 40), so a machine's memory can be split into the cache and the
 * rest. fw-bytes is what is read ahead of the position, total-bytes that
 * plus what is kept behind. Asked for asynchronously; logged with the
 * reply (log_cache_reply). */
static void log_cache_state(bs_mpv_player *p)
{
    if (!bs_mpv_files_current(&p->files) || !bs_log_enabled(BS_LOG_DEBUG))
        return;
    int64_t now = bs_mono_ns();
    if (now - p->cache_log_ns < CACHE_LOG_NS)
        return;
    p->cache_log_ns = now;
    mpv_get_property_async(p->mpv, GET_CACHE_STATE, "demuxer-cache-state", MPV_FORMAT_NODE);
}

/* demuxer-cache-state's numbers; -1 for those it doesn't have. */
static void cache_numbers(const mpv_node *state, double *fw_out, double *total_out, double *end_out, double *rd_out)
{
    double fw = -1, total = -1, end = -1, rd = -1;
    if (state->format == MPV_FORMAT_NODE_MAP) {
        for (int i = 0; i < state->u.list->num; i++) {
            const mpv_node *v = &state->u.list->values[i];
            const char *k = state->u.list->keys[i];
            double n = v->format == MPV_FORMAT_INT64 ? (double)v->u.int64
                       : v->format == MPV_FORMAT_DOUBLE ? v->u.double_ : -1;
            if (strcmp(k, "fw-bytes") == 0)
                fw = n;
            else if (strcmp(k, "total-bytes") == 0)
                total = n;
            else if (strcmp(k, "cache-end") == 0)
                end = n;
            else if (strcmp(k, "reader-pts") == 0)
                rd = n;
        }
    }
    *fw_out = fw, *total_out = total, *end_out = end, *rd_out = rd;
}

static void log_cache_reply(const mpv_event *ev)
{
    const mpv_event_property *prop = ev->data;
    if (ev->error < 0 || !prop || prop->format != MPV_FORMAT_NODE)
        return;
    double fw, total, end, rd;
    cache_numbers(prop->data, &fw, &total, &end, &rd);
    BS_LOG_D("mpv", "demuxer cache: %.1f MiB ahead, %.1f MiB total, ends at %.1f s (reading at %.1f s)",
             fw / 1048576.0, total / 1048576.0, end, rd);
}

static const char *stats_text(const struct stats_answer *a) { return a->ok && a->text[0] ? a->text : NULL; }

/* One of the Info Panel's answers (true when it was one). The batch's
 * last delivers BS_PLAYER_STATS, if the file asked about still plays. */
static bool stats_replied(bs_mpv_player *p, const mpv_event *ev,
                          void (*deliver)(void *ctx, const bs_player_event *event), void *ctx, size_t *delivered)
{
    if (ev->reply_userdata < STATS_REPLY_BASE || ev->reply_userdata >= STATS_REPLY_BASE + STATS_COUNT)
        return false;
    int i = (int)(ev->reply_userdata - STATS_REPLY_BASE);
    const mpv_event_property *prop = ev->data;
    struct stats_answer *a = &p->stats[i];
    if (ev->error >= 0 && prop && prop->format == stats_props[i].format && prop->data) {
        a->ok = true;
        switch (prop->format) {
        case MPV_FORMAT_STRING:
            snprintf(a->text, sizeof a->text, "%s", *(char **)prop->data);
            break;
        case MPV_FORMAT_INT64:
            a->integer = *(int64_t *)prop->data;
            break;
        case MPV_FORMAT_DOUBLE:
            a->number = *(double *)prop->data;
            break;
        case MPV_FORMAT_NODE: { /* demuxer-cache-state: the bytes read ahead */
            double total, end, rd;
            cache_numbers(prop->data, &a->number, &total, &end, &rd);
            break;
        }
        default:
            a->ok = false;
        }
    }
    if (i != STATS_COUNT - 1)
        return true;
    p->stats_out = false;
    uint64_t file = bs_mpv_files_current(&p->files);
    if (!file || file != p->stats_file)
        return true; /* that file ended meanwhile */
    const struct stats_answer *st = p->stats;
#define INT(k) (st[k].ok ? st[k].integer : -1)
#define NUM(k) (st[k].ok ? st[k].number : NAN)
    char audio_out[sizeof p->ao_name + sizeof p->ao_params + 8];
    snprintf(audio_out, sizeof audio_out, "%s \xc2\xb7 %s", p->ao_name, p->ao_params); /* " · " */
    bool hdr_source = bs_hdr_source(p->transfer);
    bs_player_stats stats = {
        .video_codec = stats_text(&st[ST_CODEC]),
        .width = INT(ST_W),
        .height = INT(ST_H),
        .pixel_format = stats_text(&st[ST_HW_PIXFMT]) ? stats_text(&st[ST_HW_PIXFMT]) : stats_text(&st[ST_PIXFMT]),
        .hwdec = p->hwdec_now[0] ? p->hwdec_now : NULL,
        .transfer = p->transfer[0] ? p->transfer : NULL,
        .primaries = stats_text(&st[ST_PRIMARIES]),
        .hdr10_out = p->mpv_pq,
        .sdr_why = !p->mpv_pq && hdr_source && p->hdr_why && *p->hdr_why ? p->hdr_why : NULL,
        .mastering_nits = p->mpv_pq ? p->meta.max_lum : 0,
        .max_cll = p->mpv_pq ? p->meta.max_cll : 0,
        .display_fps = NUM(ST_DISPLAY_FPS),
        .video_sync = stats_text(&st[ST_VIDEO_SYNC]),
        .video_bitrate = NUM(ST_VIDEO_BITRATE),
        .audio_bitrate = NUM(ST_AUDIO_BITRATE),
        .dropped = INT(ST_DROPPED),
        .decoder_dropped = INT(ST_DECODER_DROPPED),
        .mistimed = INT(ST_MISTIMED),
        .avsync = NUM(ST_AVSYNC),
        .audio_out = p->ao_open ? audio_out : NULL,
        .cache_s = NUM(ST_CACHE_S),
        .cache_bytes = NUM(ST_CACHE_STATE),
        .cache_speed = NUM(ST_CACHE_SPEED),
    };
#undef INT
#undef NUM
    deliver(ctx, &(bs_player_event){.kind = BS_PLAYER_STATS, .stats = &stats, .load_id = file});
    (*delivered)++;
    return true;
}

/* MPV_EVENT_SHUTDOWN: mpv's core has quit by itself (an [mpv] option such
 * as idle=no makes it quit when a file ends or is stopped) and waits for
 * its clients to go; later commands would go nowhere. Its files are closed
 * by then (END_FILE comes after the demuxer is closed), so freeing it
 * can't block on a hung read the way a stuck stop's can: the render
 * context (the GL context is current: drain runs on the loop thread) and
 * the handle are freed, and the next load starts a fresh mpv. A file the
 * core still waits on is ended for it, as an error: true when that was
 * delivered. */
static bool mpv_quit_by_itself(bs_mpv_player *p, void (*deliver)(void *ctx, const bs_player_event *event), void *ctx)
{
    BS_LOG_W("mpv", "mpv quit by itself (an [mpv] option such as idle=no?): the next Play starts a new one");
    flush_repeats(p);
    bs_mpv_stop_cleared(&p->stop); /* a stop still out has nothing left to wait for */
    uint64_t tell = bs_mpv_files_owed(&p->files); /* loading or playing, no END_FILE came */
    mpv_set_wakeup_callback(p->mpv, NULL, NULL);
    if (p->gl) {
        mpv_render_context_set_update_callback(p->gl, NULL, NULL);
        mpv_render_context_free(p->gl);
        p->gl = NULL;
    }
    mpv_terminate_destroy(p->mpv);
    p->mpv = NULL;
    bs_mpv_files_reset(&p->files);
    p->ao_open = false;
    p->hdr_file = false, p->hdr_out = BS_HDR_OUT_SDR, p->mpv_pq = false; /* the next mpv starts SDR */
    p->stats_out = false;
    atomic_store(&p->frame_flag, false);
    if (tell)
        deliver(ctx, &(bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = BS_PLAYER_END_ERROR,
                                        .text = "mpv quit",
                                        .detail = bs_mpv_last_error_detail(&p->last_error, now_ns()),
                                        .load_id = tell});
    return tell != 0;
}

size_t bs_mpv_player_drain(bs_mpv_player *p, void (*deliver)(void *ctx, const bs_player_event *event), void *ctx)
{
    size_t delivered = 0;
    release_if_quiet(p); /* no mpv (abandoned or not started): nothing open */
    if (deliver_release(p, deliver, ctx))
        delivered++;
    while (p->mpv) {
        mpv_event *ev = mpv_wait_event(p->mpv, 0);
        if (ev->event_id == MPV_EVENT_NONE) {
            bs_mpv_stop_looked(&p->stop, now_ns());
            bs_log_repeat_report r;
            if (bs_log_repeat_tick(&p->repeat, bs_mono_ns(), &r))
                log_repeats(&r);
            log_cache_state(p);
            log_hdmi_audio(p);
            break;
        }
        bs_mpv_stop_heard(&p->stop, now_ns()); /* mpv's core showed life (mpv_stop.h) */
        bs_player_event out = {0};
        bool send = false;
        switch (ev->event_id) {
        case MPV_EVENT_LOG_MESSAGE:
            log_message(p, ev->data);
            break;
        case MPV_EVENT_SET_PROPERTY_REPLY:
            if (ev->reply_userdata > TARGET_REPLY_BASE && ev->reply_userdata < LOAD_REPLY_BASE)
                target_replied(p, ev);
            break;
        case MPV_EVENT_GET_PROPERTY_REPLY:
            if (probe_answer(p, ev) || stats_replied(p, ev, deliver, ctx, &delivered))
                break;
            if (ev->reply_userdata == GET_CURRENT_AO) {
                snprintf(p->ao_name, sizeof p->ao_name, "%s", reply_string(ev));
            } else if (ev->reply_userdata == GET_AUDIO_CHANNELS) {
                BS_LOG_I("mpv", "audio out: %s %s, decoded as %s; HDMI ELD: %s", p->ao_name, p->ao_params,
                         reply_string(ev), p->eld);
            } else if (ev->reply_userdata == GET_CACHE_STATE) {
                log_cache_reply(ev);
            }
            break;
        case MPV_EVENT_COMMAND_REPLY:
            if (ev->reply_userdata > LOAD_REPLY_BASE) {
                uint64_t tell = load_replied(p, ev);
                if (!tell)
                    break; /* accepted, or refused for a file the core let go */
                out = (bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = BS_PLAYER_END_ERROR,
                                        .text = mpv_error_string(ev->error),
                                        .detail = bs_mpv_last_error_detail(&p->last_error, now_ns()),
                                        .load_id = tell};
                send = true;
            }
            break;
        case MPV_EVENT_START_FILE:
            p->cache_log_ns = bs_mono_ns(); /* the first line comes 10 s in */
            log_first_frame(p, "?"); /* the last file's, if its value never came */
            p->hwdec_now[0] = 0;     /* this file's value comes by itself */
            bs_mpv_files_start(&p->files, ((mpv_event_start_file *)ev->data)->playlist_entry_id);
            break;
        case MPV_EVENT_END_FILE: {
            mpv_event_end_file *ef = ev->data;
            uint64_t ended = 0, tell = bs_mpv_files_end(&p->files, ef->playlist_entry_id, &ended);
            bs_mpv_stop_end_file(&p->stop, ended); /* mpv got past that file: its stop is over */
            log_first_frame(p, "?");                /* its hwdec-current never came */
            flush_repeats(p);    /* a run's count before the file's end */
            if (!tell)
                break; /* a file the core has already let go of, or not one of ours */
            hdr_reset(p);
            out = (bs_player_event){.kind = BS_PLAYER_END_FILE, .end_reason = end_reason(ef->reason),
                                    .text = ef->reason == MPV_END_FILE_REASON_ERROR ? mpv_error_string(ef->error)
                                                                                     : NULL,
                                    .detail = bs_mpv_last_error_detail(&p->last_error, now_ns()),
                                    .load_id = tell};
            const char *warning = bs_mpv_last_error_warning(&p->last_error);
            BS_LOG_I("mpv", "end of file: reason %d%s%s%s%s%s%s", (int)ef->reason, out.text ? ", " : "",
                     out.text ? out.text : "", out.detail ? "; last error: " : "", out.detail ? out.detail : "",
                     warning ? "; last warning: " : "", warning ? warning : "");
            send = true;
            break;
        }
        case MPV_EVENT_SHUTDOWN:
            if (mpv_quit_by_itself(p, deliver, ctx))
                delivered++;
            continue; /* p->mpv is NULL now: the loop ends */
        case MPV_EVENT_PLAYBACK_RESTART: {
            /* The first frame of the file the core waits on: the reads
             * below are the only synchronous ones after the start (no stop
             * is out: a file stopped is let go and never gets here; ADR
             * 0005's amendment). */
            uint64_t id = bs_mpv_files_first_frame(&p->files);
            if (id) {
                /* The chapters, read now: chapter-list's change notice can
                 * come before START_FILE, when it would be dropped. Later
                 * changes still come through the observer. */
                mpv_node chapters;
                if (mpv_get_property(p->mpv, "chapter-list", MPV_FORMAT_NODE, &chapters) >= 0) {
                    deliver_chapters(&chapters, id, deliver, ctx);
                    mpv_free_node_contents(&chapters);
                    delivered++;
                }
                mpv_node tracks;
                if (mpv_get_property(p->mpv, "track-list", MPV_FORMAT_NODE, &tracks) >= 0) {
                    deliver_tracks(&tracks, id, deliver, ctx); /* before LOADED: the choice is made at LOADED */
                    mpv_free_node_contents(&tracks);
                    delivered++;
                }
                out = (bs_player_event){.kind = BS_PLAYER_LOADED, .number = configure_for_video(p),
                                        .fps = content_fps(p), .hdr_offer = hdr_offer(p), .load_id = id};
                send = true;
            }
            break;
        }
        case MPV_EVENT_PROPERTY_CHANGE: {
            mpv_event_property *prop = ev->data;
            if (ev->reply_userdata == OBS_HWDEC) {
                if (prop->format == MPV_FORMAT_STRING) {
                    BS_LOG_I("mpv", "hwdec-current = %s", *(char **)prop->data);
                    snprintf(p->hwdec_now, sizeof p->hwdec_now, "%s", *(char **)prop->data);
                    log_first_frame(p, p->hwdec_now);
                }
                break;
            }
            if (ev->reply_userdata == OBS_AUDIO_OUT) {
                p->ao_open = prop->format == MPV_FORMAT_NODE;
                if (p->ao_open)
                    audio_out_opened(p, prop->data);
                else
                    BS_LOG_D("mpv", "audio out closed");
                release_if_quiet(p);
                break;
            }
            if (ev->reply_userdata == OBS_PAUSE && prop->format == MPV_FORMAT_FLAG) {
                bool paused = *(int *)prop->data != 0;
                /* What mpv confirms, once per real change (ticket 260).
                 * The time is when the loop read the event: after a
                 * blocking display switch, not when mpv paused. */
                if (p->pause_known && paused != p->paused)
                    BS_LOG_I("mpv", "pause confirmed %s", paused ? "yes" : "no");
                p->pause_known = true;
                p->paused = paused;
                release_if_quiet(p);
            }
            uint64_t id = bs_mpv_files_current(&p->files); /* whose change this is */
            if (!id || prop->format == MPV_FORMAT_NONE)
                break;
            switch (ev->reply_userdata) {
            case OBS_TIME_POS:
                out = (bs_player_event){.kind = BS_PLAYER_TIME_POS, .number = *(double *)prop->data,
                                        .load_id = id};
                break;
            case OBS_DURATION:
                out = (bs_player_event){.kind = BS_PLAYER_DURATION, .number = *(double *)prop->data,
                                        .load_id = id};
                break;
            case OBS_PERCENT_POS:
                out = (bs_player_event){.kind = BS_PLAYER_PERCENT_POS, .number = *(double *)prop->data,
                                        .load_id = id};
                break;
            case OBS_DISPLAY_FPS:
                out = (bs_player_event){.kind = BS_PLAYER_DISPLAY_FPS, .number = *(double *)prop->data};
                break;
            case OBS_PAUSE:
                out = (bs_player_event){.kind = BS_PLAYER_PAUSE, .flag = *(int *)prop->data != 0, .load_id = id};
                break;
            case OBS_CACHE_IDLE:
                out = (bs_player_event){.kind = BS_PLAYER_CACHE_STATE, .flag = *(int *)prop->data != 0,
                                        .load_id = id};
                break;
            case OBS_CHAPTER_LIST:
                if (prop->format == MPV_FORMAT_NODE)
                    deliver_chapters(prop->data, id, deliver, ctx);
                delivered++;
                continue;
            case OBS_TRACK_LIST:
                if (prop->format == MPV_FORMAT_NODE)
                    deliver_tracks(prop->data, id, deliver, ctx);
                delivered++;
                continue;
            default:
                continue;
            }
            send = true;
            break;
        }
        default:
            break;
        }
        if (send) {
            deliver(ctx, &out);
            delivered++;
        }
    }
    return delivered;
}

bool bs_mpv_player_frame_ready(bs_mpv_player *p)
{
    if (!p->gl || !atomic_exchange(&p->frame_flag, false))
        return false;
    return (mpv_render_context_update(p->gl) & MPV_RENDER_UPDATE_FRAME) != 0;
}

void bs_mpv_player_render(bs_mpv_player *p, unsigned fbo_id, int fb_w, int fb_h)
{
    if (!p->gl)
        return;
    if (atomic_exchange(&p->frame_flag, false))
        mpv_render_context_update(p->gl);
    /* render_gl.h: GL state at its defaults on entry. The UI blends
     * (gfx.c's begin() turns it on again for the frame drawn over this). */
    glDisable(GL_BLEND);
    /* HDR10 renders into hdr_compose's 10-bit texture; mpv dithers to its depth. */
    mpv_opengl_fbo fbo = {.fbo = (int)fbo_id, .w = fb_w, .h = fb_h, .internal_format = fbo_id ? GL_RGB10_A2 : 0};
    int flip = 1, block = 0;
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
        {MPV_RENDER_PARAM_FLIP_Y, &flip},
        {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
        {MPV_RENDER_PARAM_INVALID, NULL},
    };
    mpv_render_context_render(p->gl, params);
}

bool bs_mpv_player_hdr_frame(bs_mpv_player *p)
{
    if (!p->mpv_pq)
        return false;
    int ready = bs_hdr_surface_ready(p->hdr_surface);
    if (ready < 0 && p->hdr_out == BS_HDR_OUT_HDR10) {
        /* The compositor refused the description: this file goes out as
         * SDR (the frames are composed in PQ until mpv says it isn't). */
        bool allowed = p->hdr_allowed;
        p->hdr_allowed = false;
        hdr_reapply(p, "the PQ description was refused");
        p->hdr_allowed = allowed;
    }
    return ready == 1;
}

void bs_mpv_player_hdr_shown(bs_mpv_player *p, bool pq) { bs_hdr_surface_show_pq(p->hdr_surface, pq); }

void bs_mpv_player_hdr_compose_failed(bs_mpv_player *p)
{
    if (p->compose_failed)
        return;
    /* Without the composition the frames go out tagged SDR, so mpv must
     * render SDR too (ADR 0014: the pixels and the tag agree). The surface
     * isn't usable for HDR any more this run, so every later file decides
     * SDR, and the overlay offers no HDR item. */
    p->compose_failed = true;
    BS_LOG_W("hdr", "HDR frames couldn't be composed; HDR films go out as SDR until bigscreen restarts");
    hdr_reapply(p, "the HDR composition failed");
}

void bs_mpv_player_desktop_hdr_changed(bs_mpv_player *p)
{
    /* SDL also sends this when only the headroom or SDR white changes:
     * log the state when it changed, reapply (a no-op then) either way. */
    int on = desktop_hdr(p) ? 1 : 0;
    if (on != p->desktop_hdr_said)
        BS_LOG_I("hdr", "the desktop's HDR is %s", on ? "on" : "off");
    p->desktop_hdr_said = on;
    hdr_reapply(p, "the desktop's HDR changed");
}

void bs_mpv_player_report_swap(bs_mpv_player *p)
{
    if (p->gl)
        mpv_render_context_report_swap(p->gl);
}
