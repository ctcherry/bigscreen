/* The libmpv Player adapter (src/ui/player_mpv.c) against a scripted fake
 * mpv (fake_mpv.h): what reaches the core for which file, and which calls
 * the adapter makes on mpv's core. */
#include "../test.h"
#include "fake_mpv.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/player_mpv.h"

/* ---- What the core was told ------------------------------------------------ */

typedef struct got {
    bs_player_event_kind kind;
    double number, fps;
    bool flag;
    bs_player_end_reason end_reason;
    char text[128];
} got;

static got events[64];
static size_t event_count;

static void deliver(void *ctx, const bs_player_event *e)
{
    (void)ctx;
    if (event_count == sizeof events / sizeof events[0])
        return;
    got *g = &events[event_count++];
    *g = (got){.kind = e->kind, .number = e->number, .fps = e->fps, .flag = e->flag, .end_reason = e->end_reason};
    snprintf(g->text, sizeof g->text, "%s", e->text ? e->text : "");
}

static size_t count_of(bs_player_event_kind kind)
{
    size_t n = 0;
    for (size_t i = 0; i < event_count; i++)
        n += events[i].kind == kind;
    return n;
}

static const got *find_event(bs_player_event_kind kind)
{
    for (size_t i = 0; i < event_count; i++)
        if (events[i].kind == kind)
            return &events[i];
    return NULL;
}

/* ---- The log ------------------------------------------------------------------- */

static char log_text[32768];

static void log_sink(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self;
    (void)level;
    size_t len = strlen(log_text);
    snprintf(log_text + len, sizeof log_text - len, "%s: %s\n", module, message);
}

/* ---- The bed ----------------------------------------------------------------- */

static bs_mpv_player *player;
static const bs_player_port *port;
static int window_stand_in;

static void begin(bs_log_level level)
{
    fake_mpv_reset();
    event_count = 0;
    log_text[0] = 0;
    bs_log_set_sink(log_sink, NULL);
    bs_log_set_level(level);
    fake_mpv_set_property("video-params/h", "1080");
    fake_mpv_set_property("video-params/gamma", "bt.1886");
    fake_mpv_set_property("container-fps", "23.976");
    fake_mpv_set_property("hwdec-current", "vaapi");
    fake_mpv_set_property("mpv-version", "mpv 0.42.0");
    player = bs_mpv_player_create(NULL, "auto");
    port = bs_mpv_player_port(player);
    bs_mpv_player_attach(player, (SDL_Window *)&window_stand_in);
}

static void end(void)
{
    bs_mpv_player_destroy(player);
    player = NULL;
    bs_log_set_sink(NULL, NULL);
    bs_log_set_level(BS_LOG_INFO);
    fake_mpv_reset();
}

static int load(const char *path)
{
    return port->load(port->self, &(bs_player_load){.path = path, .paused = true});
}

static void drain(void) { bs_mpv_player_drain(player, deliver, NULL); }

/* The reply id of the latest loadfile. */
static uint64_t load_reply(void)
{
    const fake_mpv_sent *s = fake_mpv_find(FAKE_MPV_COMMAND, "loadfile", 0);
    CHECK(s != NULL);
    return s ? s->reply : 0;
}

/* mpv's answer to the latest loadfile: its reply, then the file starts as `entry`. */
static void loaded_as(int64_t entry)
{
    fake_mpv_push_command_reply(load_reply(), 0, entry);
    fake_mpv_push_start_file(entry);
}

/* A file loaded and shown at its first frame, the core told. */
static void play(const char *path, int64_t entry)
{
    CHECK_INT(load(path), 0);
    loaded_as(entry);
    fake_mpv_push_playback_restart();
    drain();
}

/* ---- Tests ----------------------------------------------------------------------- */

static void test_a_file_loads_and_reports_its_first_frame(void)
{
    begin(BS_LOG_INFO);
    CHECK_INT(load("/films/a.mkv"), 0);
    CHECK_INT(fake_mpv.creates, 1);
    const fake_mpv_sent *lf = fake_mpv_find(FAKE_MPV_COMMAND, "loadfile", 0);
    CHECK(lf != NULL);
    if (lf)
        CHECK_STR(lf->text, "loadfile /films/a.mkv replace");
    loaded_as(1);
    drain();
    CHECK_INT(event_count, 0); /* nothing until the first frame */
    fake_mpv_push_playback_restart();
    drain();
    CHECK_INT(event_count, 3);
    CHECK_INT(events[0].kind, BS_PLAYER_CHAPTER_LIST);
    CHECK_INT(events[1].kind, BS_PLAYER_TRACK_LIST);
    CHECK_INT(events[2].kind, BS_PLAYER_LOADED);
    CHECK_NUM(events[2].number, 1080, 0);
    CHECK_NUM(events[2].fps, 23.976, 0.0005);
    CHECK_CONTAINS(log_text, "first frame: 1080p");
    CHECK_CONTAINS(log_text, "started in");
    /* A second restart (a seek) reports nothing new. */
    fake_mpv_push_playback_restart();
    drain();
    CHECK_INT(count_of(BS_PLAYER_LOADED), 1);
    end();
}

static void test_time_pos_reaches_the_core_only_for_the_current_file(void)
{
    begin(BS_LOG_INFO);
    CHECK_INT(load("/films/a.mkv"), 0);
    fake_mpv_push_double("time-pos", 1.0); /* before its START_FILE: an earlier file's */
    drain();
    CHECK_INT(count_of(BS_PLAYER_TIME_POS), 0);
    loaded_as(1);
    fake_mpv_push_playback_restart();
    fake_mpv_push_double("time-pos", 2.0);
    drain();
    CHECK_INT(count_of(BS_PLAYER_TIME_POS), 1);
    const got *t = find_event(BS_PLAYER_TIME_POS);
    if (t)
        CHECK_NUM(t->number, 2.0, 0);
    fake_mpv_push_end_file(1, MPV_END_FILE_REASON_EOF, 0);
    fake_mpv_push_double("time-pos", 3.0); /* after its end */
    drain();
    CHECK_INT(count_of(BS_PLAYER_TIME_POS), 1);
    CHECK_INT(count_of(BS_PLAYER_END_FILE), 1);
    end();
}

static void test_after_a_stop_nothing_of_the_file_reaches_the_core(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    size_t before = event_count;
    port->stop(port->self);
    CHECK(fake_mpv_find(FAKE_MPV_COMMAND, "stop", 0) != NULL);
    fake_mpv_push_double("time-pos", 4.0);
    fake_mpv_push_flag("pause", true);
    fake_mpv_push_end_file(1, MPV_END_FILE_REASON_STOP, 0);
    drain();
    CHECK_INT(event_count, before);
    end();
}

static void test_a_refused_loadfile_is_an_end_with_an_error(void)
{
    begin(BS_LOG_INFO);
    CHECK_INT(load("/films/missing.mkv"), 0);
    fake_mpv_push_command_reply(load_reply(), MPV_ERROR_LOADING_FAILED, 0);
    drain();
    CHECK_INT(event_count, 1);
    CHECK_INT(events[0].kind, BS_PLAYER_END_FILE);
    CHECK_INT(events[0].end_reason, BS_PLAYER_END_ERROR);
    CHECK_STR(events[0].text, "loading failed");
    end();
}

static void test_a_stuck_stop_is_abandoned_at_the_next_load(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    port->stop(port->self);
    drain();
    fake_mpv_advance_ms(1000);
    CHECK_INT(load("/films/b.mkv"), 0); /* 1 s: still the same mpv */
    CHECK_INT(fake_mpv.creates, 1);
    port->stop(port->self);
    fake_mpv_advance_ms(1001);
    CHECK_INT(load("/films/c.mkv"), 0); /* past 2 s from the first stop: a fresh mpv */
    CHECK_INT(fake_mpv.creates, 2);
    CHECK_INT(fake_mpv.destroys, 0); /* the stuck one is left behind, not destroyed */
    CHECK_CONTAINS(log_text, "at a new load");
    end();
}

int main(void)
{
    RUN(test_a_file_loads_and_reports_its_first_frame);
    RUN(test_time_pos_reaches_the_core_only_for_the_current_file);
    RUN(test_after_a_stop_nothing_of_the_file_reaches_the_core);
    RUN(test_a_refused_loadfile_is_an_end_with_an_error);
    RUN(test_a_stuck_stop_is_abandoned_at_the_next_load);
    return test_report();
}
