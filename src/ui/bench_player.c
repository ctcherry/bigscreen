/* --bench's stand-in Player; see bench_player.h. */
#include "ui/bench_player.h"

#include <stdatomic.h>

#include "core/log.h"
#include "ui/ui.h"

/* Set on the core's thread (the loop's), read there too; atomics in case
 * a load ever comes from elsewhere. */
static atomic_bool loaded_due;
static atomic_bool stats_due; /* dev: request_stats asked */
static atomic_uint loads;
static bool dev; /* BIGSCREEN_DEV_FAKE_PLAYER: tracks and a wake too */
static bs_display_port display;

static int fake_load(void *self, const bs_player_load *load)
{
    (void)self;
    (void)load;
    atomic_fetch_add(&loads, 1);
    atomic_store(&loaded_due, true);
    BS_LOG_I("bench", "the stand-in Player took a load (no file opened, no display switch)");
    if (dev)
        bs_ui_wake(BS_WAKE_STARTUP); /* read by the poll every pass */
    return 0;
}

static void fake_stop(void *self)
{
    (void)self;
    atomic_store(&loaded_due, false);
}

static void fake_pause(void *self, bool paused) { (void)self, (void)paused; }
static void fake_seek(void *self, double position_s, bool exact) { (void)self, (void)position_s, (void)exact; }
static void fake_track(void *self, int64_t id) { (void)self, (void)id; }
static void fake_fps(void *self, double fps) { (void)self, (void)fps; }

static void fake_request_stats(void *self)
{
    (void)self;
    atomic_store(&stats_due, true);
    bs_ui_wake(BS_WAKE_STARTUP); /* read by the poll every pass */
}

static const bs_player_port player = {
    .load = fake_load,
    .set_pause = fake_pause,
    .seek = fake_seek,
    .set_audio_track = fake_track,
    .set_subtitle_track = fake_track,
    .stop = fake_stop,
    .set_display_fps_override = fake_fps,
};

/* Dev: the same, with made-up stats for the Info Panel. */
static const bs_player_port dev_player = {
    .load = fake_load,
    .set_pause = fake_pause,
    .seek = fake_seek,
    .set_audio_track = fake_track,
    .set_subtitle_track = fake_track,
    .stop = fake_stop,
    .set_display_fps_override = fake_fps,
    .request_stats = fake_request_stats,
};

static bool no_mode(void *self, bs_display_mode *out)
{
    (void)self, (void)out;
    return false;
}

static bool no_switch(void *self, const bs_display_mode *mode)
{
    (void)self, (void)mode;
    return false;
}

void bs_bench_player_install(bs_ports *ports)
{
    ports->player = &player;
    if (ports->display) {
        /* The real adapter for the rest (Display loss, the backstop), but
         * no mode read, switch or put-back. */
        display = *ports->display;
        display.current_mode = no_mode;
        display.request_mode = no_switch;
        display.restore_mode = no_switch;
        ports->display = &display;
    }
}

void bs_bench_player_install_dev(bs_ports *ports)
{
    dev = true;
    bs_bench_player_install(ports);
    ports->player = &dev_player;
    BS_LOG_W("bench", "BIGSCREEN_DEV_FAKE_PLAYER: Play uses a stand-in Player (no file, no display switch)");
}

/* The dev stand-in's tracks: a film with a few English tracks of each kind
 * and more languages than fit the picker once they are shown. */
static const bs_player_track dev_tracks[] = {
    {.id = 1, .audio = true, .lang = "eng", .codec = "truehd", .codec_profile = "Dolby TrueHD + Dolby Atmos",
     .channels = 8, .is_default = true, .selected = true},
    {.id = 2, .audio = true, .lang = "eng", .codec = "ac3", .channels = 6},
    {.id = 3, .audio = true, .lang = "eng", .title = "Commentary", .codec = "ac3", .channels = 2},
    {.id = 4, .audio = true, .lang = "fra", .codec = "ac3", .channels = 6},
    {.id = 5, .audio = true, .lang = "deu", .codec = "ac3", .channels = 6},
    {.id = 6, .audio = true, .lang = "spa", .codec = "ac3", .channels = 6},
    {.id = 7, .audio = true, .lang = "ita", .codec = "ac3", .channels = 6},
    {.id = 8, .audio = true, .lang = "jpn", .codec = "ac3", .channels = 6},
    {.id = 9, .audio = true, .lang = "por", .codec = "ac3", .channels = 6},
    {.id = 10, .audio = true, .lang = "rus", .codec = "ac3", .channels = 6},
    {.id = 11, .audio = true, .lang = "kor", .codec = "ac3", .channels = 6},
    {.id = 12, .audio = true, .lang = "cmn", .codec = "ac3", .channels = 6},
    {.id = 1, .lang = "eng", .codec = "subrip"},
    {.id = 2, .lang = "eng", .codec = "subrip", .forced = true},
    {.id = 3, .lang = "eng", .codec = "subrip", .hearing_impaired = true},
    {.id = 4, .lang = "fra", .codec = "subrip"},
    {.id = 5, .lang = "deu", .codec = "subrip"},
    {.id = 6, .lang = "spa", .codec = "subrip"},
    {.id = 7, .lang = "ita", .codec = "subrip"},
    {.id = 8, .lang = "jpn", .codec = "subrip"},
    {.id = 9, .lang = "por", .codec = "subrip"},
    {.id = 10, .lang = "nld", .codec = "subrip"},
    {.id = 11, .lang = "swe", .codec = "subrip"},
    {.id = 12, .lang = "kor", .codec = "subrip"},
};

/* The dev stand-in's stats: a 4K HDR10 film going out as HDR10. */
static void send_dev_stats(bs_core *core)
{
    bs_player_stats stats = {
        .video_codec = "hevc", .width = 3840, .height = 2160, .pixel_format = "p010", .hwdec = "vaapi",
        .transfer = "pq", .primaries = "bt.2020", .hdr10_out = true, .mastering_nits = 1000, .max_cll = 846,
        .display_fps = 23.976023, .video_sync = "audio", .video_bitrate = 58.3e6, .audio_bitrate = 4.6e6,
        .dropped = 0, .decoder_dropped = 0, .mistimed = -1, .avsync = 0.0021,
        .audio_out = "pipewire \xc2\xb7 48000 Hz 7.1 (8 ch, floatp)",
        .cache_s = 41.6, .cache_bytes = 312.0 * 1048576, .cache_speed = 14.2e6,
    };
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_STATS, .stats = &stats});
}

void bs_bench_player_poll(bs_core *core)
{
    if (core && dev && atomic_exchange(&stats_due, false))
        send_dev_stats(core);
    if (!core || !atomic_exchange(&loaded_due, false))
        return;
    bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});
    if (dev)
        bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_TRACK_LIST, .tracks = dev_tracks,
                                                         .track_count = sizeof dev_tracks / sizeof *dev_tracks});
}

unsigned bs_bench_player_loads(void) { return atomic_load(&loads); }
