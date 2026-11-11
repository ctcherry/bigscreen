/* --bench's stand-in Player; see bench_player.h. */
#include "ui/bench_player.h"

#include <stdatomic.h>

#include "core/log.h"

/* Set on the core's thread (the loop's), read there too; atomics in case
 * a load ever comes from elsewhere. */
static atomic_bool loaded_due;
static atomic_uint loads;
static bs_display_port display;

static int fake_load(void *self, const bs_player_load *load)
{
    (void)self;
    (void)load;
    atomic_fetch_add(&loads, 1);
    atomic_store(&loaded_due, true);
    BS_LOG_I("bench", "the stand-in Player took a load (no file opened, no display switch)");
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

static const bs_player_port player = {
    .load = fake_load,
    .set_pause = fake_pause,
    .seek = fake_seek,
    .set_audio_track = fake_track,
    .set_subtitle_track = fake_track,
    .stop = fake_stop,
    .set_display_fps_override = fake_fps,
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

void bs_bench_player_poll(bs_core *core)
{
    if (core && atomic_exchange(&loaded_due, false))
        bs_core_on_player_event(core, &(bs_player_event){.kind = BS_PLAYER_LOADED, .number = 1080});
}

unsigned bs_bench_player_loads(void) { return atomic_load(&loads); }
