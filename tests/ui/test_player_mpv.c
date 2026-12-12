/* The libmpv Player adapter (src/ui/player_mpv.c) against a scripted fake
 * mpv (fake_mpv.h): what reaches the core for which file, and which calls
 * the adapter makes on mpv's core. */
#include "../test.h"
#include "fake_hdr_surface.h"
#include "fake_mpv.h"

#include <math.h>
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
    uint64_t load_id;
    bool hdr_offer;
    char text[128];
    /* STATS: a few of them. */
    char codec[16], hwdec[16], pixfmt[16];
    int64_t width, dropped, mistimed;
    double display_fps, cache_bytes, avsync;
    bool hdr10_out, audio_out;
} got;

static got events[64];
static size_t event_count;

static void deliver(void *ctx, const bs_player_event *e)
{
    (void)ctx;
    if (event_count == sizeof events / sizeof events[0])
        return;
    got *g = &events[event_count++];
    *g = (got){.kind = e->kind, .number = e->number, .fps = e->fps, .flag = e->flag, .end_reason = e->end_reason,
              .load_id = e->load_id, .hdr_offer = e->hdr_offer};
    snprintf(g->text, sizeof g->text, "%s", e->text ? e->text : "");
    if (e->stats) {
        const bs_player_stats *st = e->stats;
        snprintf(g->codec, sizeof g->codec, "%s", st->video_codec ? st->video_codec : "(null)");
        snprintf(g->hwdec, sizeof g->hwdec, "%s", st->hwdec ? st->hwdec : "(null)");
        snprintf(g->pixfmt, sizeof g->pixfmt, "%s", st->pixel_format ? st->pixel_format : "(null)");
        g->width = st->width, g->dropped = st->dropped, g->mistimed = st->mistimed;
        g->display_fps = st->display_fps, g->cache_bytes = st->cache_bytes, g->avsync = st->avsync;
        g->hdr10_out = st->hdr10_out, g->audio_out = st->audio_out != NULL;
    }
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

static size_t log_lines_with(const char *needle)
{
    size_t n = 0;
    for (const char *s = log_text; (s = strstr(s, needle)); s += strlen(needle))
        n++;
    return n;
}

/* ---- The bed ----------------------------------------------------------------- */

static bs_mpv_player *player;
static const bs_player_port *port;
static int window_stand_in;
static uint64_t next_load_id;

static void begin_with(bs_log_level level, const char *hwdec)
{
    fake_mpv_reset();
    event_count = 0;
    next_load_id = 0;
    log_text[0] = 0;
    bs_log_set_sink(log_sink, NULL);
    bs_log_set_level(level);
    fake_mpv_set_property("video-params/h", "1080");
    fake_mpv_set_property("video-params/gamma", "bt.1886");
    fake_mpv_set_property("container-fps", "23.976");
    fake_mpv_set_property("hwdec-current", "vaapi");
    fake_mpv_set_property("mpv-version", "mpv 0.42.0");
    player = bs_mpv_player_create(NULL, hwdec);
    port = bs_mpv_player_port(player);
    bs_mpv_player_attach(player, (SDL_Window *)&window_stand_in);
}

static void begin(bs_log_level level) { begin_with(level, "auto"); }

static void end(void)
{
    bs_mpv_player_destroy(player);
    player = NULL;
    bs_log_set_sink(NULL, NULL);
    bs_log_set_level(BS_LOG_INFO);
    fake_mpv_reset();
}

/* Each load has the next id, from 1, as the core gives them. */
static int load(const char *path)
{
    return port->load(port->self, &(bs_player_load){.path = path, .paused = true, .id = ++next_load_id});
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

/* ---- HDR output (.scratch/hdr-output) ---------------------------------------------- */

/* The last value the adapter set on a property, "" if none. */
static const char *last_set(const char *name)
{
    const fake_mpv_sent *s = fake_mpv_find(FAKE_MPV_SET, name, 0);
    return s ? s->text : "";
}

/* mpv confirms the latest target-trc set (in order, as mpv answers). */
static void confirm_target(void)
{
    const fake_mpv_sent *t = fake_mpv_find(FAKE_MPV_SET, "target-trc", 0);
    CHECK(t != NULL);
    if (t)
        fake_mpv_push_set_reply(t->reply, 0);
    drain();
}

/* A frame as the loop draws it: composed in PQ when the Player says so,
 * then tagged. Returns whether it was PQ. */
static bool frame(void)
{
    bool pq = bs_mpv_player_hdr_frame(player);
    bs_mpv_player_hdr_shown(player, pq);
    return pq;
}

/* A 2160p PQ file with its mastering data, on a 10-bit window whose
 * surface can be tagged and whose desktop is in HDR. */
static void begin_hdr(void)
{
    begin(BS_LOG_INFO);
    fake_hdr = (fake_hdr_state){.available = true};
    fake_mpv.desktop_hdr = true;
    bs_mpv_player_set_fb_bits(player, 10);
    fake_mpv_set_property("video-params/h", "2160");
    fake_mpv_set_property("video-params/gamma", "pq");
    fake_mpv_set_property("video-params/max-luma", "4000");
    fake_mpv_set_property("video-params/min-luma", "0.005");
    fake_mpv_set_property("video-params/max-cll", "1200");
    fake_mpv_set_property("video-params/max-fall", "300");
}

static int load_hdr(const char *path, bool allowed)
{
    return port->load(port->self,
                      &(bs_player_load){.path = path, .paused = true, .id = ++next_load_id, .hdr_allowed = allowed});
}

static void play_hdr(bool allowed)
{
    CHECK_INT(load_hdr("/films/hdr.mkv", allowed), 0);
    loaded_as((int64_t)next_load_id);
    fake_mpv_push_playback_restart();
    fake_mpv_push_string("hwdec-current", "vaapi");
    drain();
}

static void test_an_hdr10_file_goes_out_as_hdr10_with_its_metadata(void)
{
    begin_hdr();
    play_hdr(true);
    CHECK_STR(last_set("target-trc"), "pq");
    CHECK_STR(last_set("target-prim"), "bt.2020");
    CHECK_STR(last_set("tone-mapping"), "auto");
    CHECK_STR(last_set("vf"), "format:dolbyvision=no"); /* DV plays its HDR10 base layer */
    CHECK_INT(fake_hdr.describes, 1);
    CHECK_INT(fake_hdr.last_meta.max_lum, 4000);
    CHECK_INT(fake_hdr.last_meta.max_cll, 1200);
    CHECK_INT(fake_hdr.last_meta.max_fall, 300);
    CHECK_CONTAINS(log_text, "HDR10 out (mastering 4000 cd/m², MaxCLL 1200)");
    end();
}

/* The frames follow what mpv renders, not the decision: PQ only once mpv
 * has confirmed target-trc=pq, SDR again only once it confirms auto. */
static void test_frames_and_tag_follow_what_mpv_confirmed(void)
{
    begin_hdr();
    play_hdr(true);
    CHECK(!frame()); /* decided, but mpv may still render SDR */
    CHECK(!fake_hdr.shown);
    confirm_target();
    CHECK(frame());
    CHECK(fake_hdr.shown);
    CHECK(frame());
    CHECK_INT(fake_hdr.tag_changes, 1);
    port->stop(port->self);
    CHECK_STR(last_set("target-trc"), "auto");
    CHECK(frame()); /* until mpv says it renders SDR */
    confirm_target();
    CHECK(!frame());
    CHECK(!fake_hdr.shown);
    end();
}

/* A set overtaken by a later one says nothing about what mpv renders. */
static void test_an_overtaken_target_reply_is_ignored(void)
{
    begin_hdr();
    play_hdr(true);
    const fake_mpv_sent *first = fake_mpv_find(FAKE_MPV_SET, "target-trc", 0);
    uint64_t pq_reply = first ? first->reply : 0;
    port->set_hdr_allowed(port->self, false); /* auto sent after pq */
    fake_mpv_push_set_reply(pq_reply, 0);
    drain();
    CHECK(!frame());
    end();
}

static void test_a_desktop_in_sdr_keeps_todays_clip(void)
{
    begin_hdr();
    fake_mpv.desktop_hdr = false;
    play_hdr(true);
    CHECK_STR(last_set("target-trc"), "auto");
    CHECK_STR(last_set("tone-mapping"), "clip");
    CHECK_INT(fake_hdr.describes, 0);
    confirm_target();
    CHECK(!frame());
    CHECK_CONTAINS(log_text, "HDR clipped to SDR (desktop SDR)");
    /* Plasma's HDR goes on while it plays: HDR10 from then on. */
    fake_mpv.desktop_hdr = true;
    bs_mpv_player_desktop_hdr_changed(player);
    CHECK_STR(last_set("target-trc"), "pq");
    confirm_target();
    CHECK(frame());
    end();
}

/* A change that changes nothing (SDL's HDR event as the window appears)
 * sends nothing: no vf reset, no round trip mid-film. */
static void test_reapplying_the_same_decision_sends_nothing(void)
{
    begin_hdr();
    play_hdr(true);
    size_t sent = fake_mpv.sent_count;
    bs_mpv_player_desktop_hdr_changed(player);
    CHECK_INT(fake_mpv.sent_count, sent);
    CHECK_INT(fake_hdr.describes, 1);
    end();
}

static void test_the_titles_choice_turns_it_off_and_on_live(void)
{
    begin_hdr();
    play_hdr(false);
    CHECK_CONTAINS(log_text, "(HDR off)");
    const got *l = find_event(BS_PLAYER_LOADED);
    CHECK(l && l->hdr_offer); /* the overlay offers to turn it on */
    port->set_hdr_allowed(port->self, true);
    CHECK_STR(last_set("target-trc"), "pq");
    confirm_target();
    CHECK(frame());
    port->set_hdr_allowed(port->self, false);
    CHECK_STR(last_set("target-trc"), "auto");
    CHECK_STR(last_set("tone-mapping"), "clip");
    confirm_target();
    CHECK(!frame());
    CHECK(!fake_hdr.shown);
    end();
}

static void test_an_8_bit_window_or_no_tag_stays_sdr(void)
{
    begin_hdr();
    bs_mpv_player_set_fb_bits(player, 8);
    play_hdr(true);
    CHECK_INT(fake_hdr.creates, 0);
    CHECK_CONTAINS(log_text, "8 bits a channel");
    CHECK_STR(last_set("tone-mapping"), "clip");
    end();
    begin_hdr();
    fake_hdr.available = false;
    play_hdr(true);
    CHECK_INT(fake_hdr.creates, 1);
    CHECK_CONTAINS(log_text, "(no HDR surface here)");
    end();
}

/* The compositor refuses the description: back to SDR, never a PQ frame. */
static void test_a_refused_description_goes_back_to_sdr(void)
{
    begin_hdr();
    fake_hdr.refuse = true;
    play_hdr(true);
    confirm_target(); /* mpv renders PQ */
    CHECK(!frame());
    CHECK(!fake_hdr.shown);
    CHECK_STR(last_set("target-trc"), "auto");
    end();
}

static void test_an_sdr_file_on_an_hdr_desktop_stays_sdr(void)
{
    begin_hdr();
    fake_mpv_set_property("video-params/gamma", "bt.1886");
    play_hdr(true);
    CHECK_INT(fake_hdr.creates, 0);
    CHECK_INT(fake_hdr.describes, 0);
    CHECK_STR(last_set("target-trc"), "auto");
    CHECK(strstr(log_text, "HDR10 out") == NULL);
    const got *l = find_event(BS_PLAYER_LOADED);
    CHECK(l && !l->hdr_offer);
    end();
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
    for (size_t i = 0; i < event_count; i++)
        CHECK_INT(events[i].load_id, 1); /* each says which load it is about */
    fake_mpv_push_string("hwdec-current", "vaapi"); /* the first-frame line waits for it */
    drain();
    CHECK_INT(event_count, 3);
    CHECK_CONTAINS(log_text, "first frame: 1080p");
    CHECK_CONTAINS(log_text, "started in");
    fake_mpv_push_double("display-fps", 60.0);
    fake_mpv_push_double("time-pos", 1.0);
    drain();
    CHECK_INT(event_count, 5);
    CHECK_INT(events[3].kind, BS_PLAYER_DISPLAY_FPS);
    CHECK_INT(events[3].load_id, 0); /* about no file */
    CHECK_INT(events[4].kind, BS_PLAYER_TIME_POS);
    CHECK_INT(events[4].load_id, 1);
    /* A second restart (a seek) reports nothing new. */
    fake_mpv_push_playback_restart();
    drain();
    CHECK_INT(count_of(BS_PLAYER_LOADED), 1);
    end();
}

/* Ticket 226: the library is opened ahead of the first Play, but no mpv is
 * started for it, and once one has started there is nothing to open. */
static void test_preload_opens_the_library_and_starts_no_mpv(void)
{
    begin(BS_LOG_INFO);
    bs_mpv_player_preload(player);
    CHECK_INT(fake_mpv.preloads, 1);
    CHECK_INT(fake_mpv.creates, 0);
    play("/films/a.mkv", 1);
    CHECK_INT(fake_mpv.creates, 1);
    bs_mpv_player_preload(player);
    CHECK_INT(fake_mpv.preloads, 1);
    bs_mpv_player_preload(NULL); /* no Player (--bench's stand-in) */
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
    CHECK_INT(events[0].load_id, 1);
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

/* ---- No synchronous call after the start, except at the first frame (step 9) ---- */

static void test_a_load_on_a_handle_whose_stop_is_out_makes_no_synchronous_call(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    port->stop(port->self);
    fake_mpv_core_hung(true);
    fake_mpv_advance_ms(500);
    CHECK_INT(load("/films/b.mkv"), 0); /* inside 2 s: the same mpv */
    CHECK_INT(fake_mpv.creates, 1);
    drain();
    CHECK_INT(fake_mpv.sync_calls_while_hung, 0);
    end();
}

static void test_the_drain_makes_no_synchronous_call_outside_a_first_frame(void)
{
    begin(BS_LOG_DEBUG);
    play("/films/a.mkv", 1);
    fake_mpv_core_hung(true);
    fake_mpv_push_double("time-pos", 1.0);
    fake_mpv_push_double("duration", 5400.0);
    fake_mpv_push_double("percent-pos", 0.1);
    fake_mpv_push_flag("pause", false);
    fake_mpv_push_flag("demuxer-cache-idle", false);
    fake_mpv_push_string("hwdec-current", "vaapi");
    fake_mpv_push_audio_out(48000, "5.1", 6, "floatp");
    fake_mpv_push_log("ffmpeg", MPV_LOG_LEVEL_WARN, "a warning\n");
    fake_mpv_push_log("cplayer", MPV_LOG_LEVEL_DEBUG, "a debug line\n");
    drain();
    for (int i = 0; i < 11; i++) {
        fake_mpv_advance_ms(1000);
        fake_mpv_push_double("time-pos", 2.0 + i);
        drain();
    }
    CHECK_INT(fake_mpv.sync_calls_while_hung, 0);
    /* The cache line asked for asynchronously instead. */
    CHECK_INT(fake_mpv_count(FAKE_MPV_GET, "demuxer-cache-state", 0), 1);
    end();
}

static void test_the_cache_line_is_logged_once_per_mpv(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    port->stop(port->self);
    fake_mpv_push_end_file(1, MPV_END_FILE_REASON_STOP, 0);
    drain();
    play("/films/b.mkv", 2);
    CHECK_INT(log_lines_with("mpv: cache: "), 1);
    /* A stop that never ends: the next load after 2 s starts a fresh mpv. */
    port->stop(port->self);
    fake_mpv_advance_ms(2100);
    play("/films/c.mkv", 1);
    CHECK_INT(fake_mpv.creates, 2);
    CHECK_INT(log_lines_with("mpv: cache: "), 2);
    end();
}

static void test_the_audio_out_line_waits_for_its_two_replies(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    size_t mark = fake_mpv.sent_count;
    fake_mpv_push_audio_out(48000, "5.1", 6, "floatp");
    drain();
    const fake_mpv_sent *ao = fake_mpv_find(FAKE_MPV_GET, "current-ao", mark);
    const fake_mpv_sent *ch = fake_mpv_find(FAKE_MPV_GET, "audio-params/channels", mark);
    CHECK(ao != NULL);
    CHECK(ch != NULL);
    CHECK_INT(log_lines_with("audio out: "), 0);
    if (ao && ch) {
        fake_mpv_push_get_reply(ao->reply, "current-ao", 0, "pipewire");
        drain();
        CHECK_INT(log_lines_with("audio out: "), 0);
        fake_mpv_push_get_reply(ch->reply, "audio-params/channels", 0, "5.1(side)");
        drain();
    }
    CHECK_INT(log_lines_with("audio out: "), 1);
    CHECK_CONTAINS(log_text, "audio out: pipewire 48000 Hz 5.1 (6 ch, floatp), decoded as 5.1(side); HDMI ELD: ");
    CHECK_INT(fake_mpv_reads_of("current-ao") + fake_mpv_reads_of("audio-out-params/samplerate"), 0);
    end();
}

/* The render context loads only the interop the platform's hwdec needs
 * (ticket 227): vaapi on Linux, none for Windows' d3d11va-copy; [mpv]'s
 * gpu-hwdec-interop still wins, and an [mpv] hwdec picks its own. */
static void test_the_interop_follows_the_hwdec(void)
{
    begin_with(BS_LOG_INFO, "vaapi");
    CHECK_INT(load("/films/a.mkv"), 0);
    CHECK(fake_mpv_option("gpu-hwdec-interop") != NULL);
    if (fake_mpv_option("gpu-hwdec-interop"))
        CHECK_STR(fake_mpv_option("gpu-hwdec-interop"), "vaapi");
    CHECK_CONTAINS(log_text, "gpu-hwdec-interop=vaapi)");
    end();

    begin_with(BS_LOG_INFO, "d3d11va-copy");
    CHECK_INT(load("/films/a.mkv"), 0);
    CHECK(fake_mpv_option("gpu-hwdec-interop") != NULL);
    if (fake_mpv_option("gpu-hwdec-interop"))
        CHECK_STR(fake_mpv_option("gpu-hwdec-interop"), "no");
    end();

    static const bs_player_option own[] = {{"gpu-hwdec-interop", "all"}};
    begin_with(BS_LOG_INFO, "vaapi");
    CHECK_INT(port->load(port->self, &(bs_player_load){.path = "/films/a.mkv", .paused = true, .id = ++next_load_id,
                                                       .options = own, .option_count = 1}),
              0);
    CHECK(fake_mpv_option("gpu-hwdec-interop") != NULL);
    if (fake_mpv_option("gpu-hwdec-interop"))
        CHECK_STR(fake_mpv_option("gpu-hwdec-interop"), "all");
    CHECK_CONTAINS(log_text, "gpu-hwdec-interop=[mpv])");
    end();

    static const bs_player_option nvdec[] = {{"hwdec", "nvdec"}};
    begin_with(BS_LOG_INFO, "vaapi");
    CHECK_INT(port->load(port->self, &(bs_player_load){.path = "/films/a.mkv", .paused = true, .id = ++next_load_id,
                                                       .options = nvdec, .option_count = 1}),
              0);
    CHECK(fake_mpv_option("gpu-hwdec-interop") == NULL); /* mpv's default: every interop, cuda's included */
    CHECK_CONTAINS(log_text, "gpu-hwdec-interop=auto)");
    end();
}

static void test_the_first_frame_line_uses_the_observed_hwdec(void)
{
    begin(BS_LOG_INFO);
    CHECK_INT(load("/films/a.mkv"), 0);
    loaded_as(1);
    fake_mpv_push_string("hwdec-current", "vaapi-copy"); /* the sync read would say "vaapi" */
    fake_mpv_push_playback_restart();
    drain();
    CHECK_CONTAINS(log_text, "hwdec-current=vaapi-copy");
    CHECK_INT(fake_mpv_reads_of("hwdec-current"), 0);
    end();
    /* The value after the first frame (as under Wine): the line waits for
     * it and carries it. */
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    CHECK_INT(log_lines_with("first frame: "), 0);
    fake_mpv_push_string("hwdec-current", "d3d11va-copy");
    drain();
    CHECK_INT(log_lines_with("first frame: "), 1);
    CHECK_CONTAINS(log_text, "first frame: 1080p, transfer ");
    CHECK_CONTAINS(log_text, "hwdec-current=d3d11va-copy, video-sync=display-resample");
    /* The next file doesn't inherit it: its line waits for its own. */
    CHECK_INT(load("/films/b.mkv"), 0);
    loaded_as(2);
    fake_mpv_push_playback_restart();
    drain();
    CHECK_INT(log_lines_with("first frame: "), 1);
    fake_mpv_push_string("hwdec-current", "no");
    drain();
    CHECK_INT(log_lines_with("first frame: "), 2);
    CHECK_CONTAINS(log_text, "hwdec-current=no, ");
    end();
    /* None ever observed: "?" at the file's end. */
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    fake_mpv_push_end_file(1, MPV_END_FILE_REASON_EOF, 0);
    drain();
    CHECK_INT(log_lines_with("first frame: "), 1);
    CHECK_CONTAINS(log_text, "hwdec-current=?, ");
    end();
}

/* The synchronous reads made from the first frame on, as one string. */
static void reads_since(size_t from, char *out, size_t size)
{
    out[0] = 0;
    for (size_t i = from; i < fake_mpv.read_count; i++) {
        size_t len = strlen(out);
        snprintf(out + len, size - len, "%s%s", i > from ? " " : "", fake_mpv.reads[i]);
    }
}

static void test_the_first_frame_reads_are_exactly_six(void)
{
    char reads[512];
    begin(BS_LOG_INFO);
    CHECK_INT(load("/films/a.mkv"), 0);
    loaded_as(1);
    drain();
    size_t from = fake_mpv.read_count;
    fake_mpv_push_playback_restart();
    drain();
    reads_since(from, reads, sizeof reads);
    CHECK_STR(reads, "chapter-list track-list video-params/h video-params/gamma container-fps");
    end();
    /* No container-fps: the estimate, the sixth. */
    begin(BS_LOG_INFO);
    fake_mpv_set_property("container-fps", NULL);
    fake_mpv_set_property("estimated-vf-fps", "25");
    CHECK_INT(load("/films/a.mkv"), 0);
    loaded_as(1);
    drain();
    from = fake_mpv.read_count;
    fake_mpv_push_playback_restart();
    drain();
    reads_since(from, reads, sizeof reads);
    CHECK_STR(reads, "chapter-list track-list video-params/h video-params/gamma container-fps estimated-vf-fps");
    const got *l = find_event(BS_PLAYER_LOADED);
    if (l)
        CHECK_NUM(l->fps, 25, 0);
    end();
}

/* ---- The Info Panel (port request_stats) --------------------------------------- */

/* mpv's answers to every get the adapter sent since `mark`, in order: a
 * few known (the codec, the drops, display-fps, the cache), the rest
 * unavailable, as for a file with no audio. */
static void answer_stats_gets(size_t mark)
{
    for (size_t i = mark; i < fake_mpv.sent_count; i++) {
        const fake_mpv_sent *g = &fake_mpv.sent[i];
        if (g->kind != FAKE_MPV_GET)
            continue;
        if (strcmp(g->name, "current-tracks/video/codec") == 0)
            fake_mpv_push_get_reply(g->reply, g->name, 0, "hevc");
        else if (strcmp(g->name, "video-params/hw-pixelformat") == 0)
            fake_mpv_push_get_reply(g->reply, g->name, 0, "p010");
        else if (strcmp(g->name, "video-params/pixelformat") == 0)
            fake_mpv_push_get_reply(g->reply, g->name, 0, "vaapi");
        else if (strcmp(g->name, "video-params/w") == 0)
            fake_mpv_push_get_number_reply(g->reply, g->name, MPV_FORMAT_INT64, 3840);
        else if (strcmp(g->name, "frame-drop-count") == 0)
            fake_mpv_push_get_number_reply(g->reply, g->name, MPV_FORMAT_INT64, 5);
        else if (strcmp(g->name, "display-fps") == 0)
            fake_mpv_push_get_number_reply(g->reply, g->name, MPV_FORMAT_DOUBLE, 23.976);
        else if (strcmp(g->name, "demuxer-cache-state") == 0)
            fake_mpv_push_cache_state_reply(g->reply, 10 << 20, 12 << 20);
        else
            fake_mpv_push_get_reply(g->reply, g->name, MPV_ERROR_PROPERTY_UNAVAILABLE, NULL);
    }
}

/* Stats are read with asynchronous gets only (ADR 0005's amendment),
 * one batch at a time, and the batch's last answer reaches the core as
 * one STATS for the playing file, what mpv couldn't say unknown. */
static void test_stats_are_read_asynchronously_and_reach_the_core_once(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    fake_mpv_push_string("hwdec-current", "vaapi");
    drain();
    CHECK(port->request_stats != NULL);
    size_t mark = fake_mpv.sent_count, sync = fake_mpv.sync_calls;
    event_count = 0;
    port->request_stats(port->self);
    size_t asked = fake_mpv.sent_count - mark;
    CHECK(asked >= 10);
    CHECK_INT(fake_mpv_count(FAKE_MPV_GET, "frame-drop-count", mark), 1);
    port->request_stats(port->self); /* the first batch is still out */
    CHECK_INT(fake_mpv.sent_count - mark, asked);
    answer_stats_gets(mark);
    drain();
    CHECK_INT(fake_mpv.sync_calls, sync);
    CHECK_INT(count_of(BS_PLAYER_STATS), 1);
    const got *g = find_event(BS_PLAYER_STATS);
    if (g) {
        CHECK_INT(g->load_id, 1);
        CHECK_STR(g->codec, "hevc");
        CHECK_STR(g->hwdec, "vaapi");
        CHECK_STR(g->pixfmt, "p010"); /* the hardware surface's format */
        CHECK_INT(g->width, 3840);
        CHECK_INT(g->dropped, 5);
        CHECK_INT(g->mistimed, -1);
        CHECK(fabs(g->display_fps - 23.976) < 1e-9);
        CHECK(fabs(g->cache_bytes - (10 << 20)) < 1);
        CHECK(isnan(g->avsync));
        CHECK(!g->hdr10_out);
        CHECK(!g->audio_out); /* no audio output open */
    }
    /* Answered: the next ask is sent. */
    mark = fake_mpv.sent_count;
    port->request_stats(port->self);
    CHECK_INT(fake_mpv.sent_count - mark, asked);
    end();
}

/* A file that ended before its answers came gets no STATS, and with no
 * file playing nothing is asked. */
static void test_stats_for_a_file_that_ended_are_dropped(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    size_t mark = fake_mpv.sent_count;
    port->request_stats(port->self);
    port->stop(port->self);
    fake_mpv_push_end_file(1, MPV_END_FILE_REASON_STOP, 0);
    answer_stats_gets(mark);
    event_count = 0;
    drain();
    CHECK_INT(count_of(BS_PLAYER_STATS), 0);
    mark = fake_mpv.sent_count;
    port->request_stats(port->self);
    CHECK_INT(fake_mpv.sent_count - mark, 0);
    end();
}

/* ---- Per-file bookkeeping and per-load stops (step 11) ------------------------ */

/* The reply id of the nth loadfile sent (from 0). */
static uint64_t nth_load_reply(size_t n)
{
    for (size_t i = 0; i < fake_mpv.sent_count; i++)
        if (fake_mpv.sent[i].kind == FAKE_MPV_COMMAND && strcmp(fake_mpv.sent[i].name, "loadfile") == 0 && !n--)
            return fake_mpv.sent[i].reply;
    CHECK(!"no such loadfile");
    return 0;
}

/* UL-7's reproduction (BIGSCREEN_ACTIONS=select,back,select): Play, Stop
 * and Play again before the loop reads anything mpv sent. */
static void test_load_stop_load_before_any_event_is_read(void)
{
    begin(BS_LOG_INFO);
    CHECK_INT(load("/films/a.mkv"), 0);
    port->stop(port->self);
    CHECK_INT(load("/films/b.mkv"), 0);
    fake_mpv_push_command_reply(nth_load_reply(0), 0, 1);
    fake_mpv_push_command_reply(nth_load_reply(1), 0, 2);
    fake_mpv_push_start_file(1);
    fake_mpv_push_double("time-pos", 7.0); /* A's */
    fake_mpv_push_end_file(1, MPV_END_FILE_REASON_STOP, 0);
    fake_mpv_push_start_file(2);
    fake_mpv_push_playback_restart();
    fake_mpv_push_double("time-pos", 0.5); /* B's */
    drain();
    CHECK_INT(count_of(BS_PLAYER_END_FILE), 0);
    CHECK_INT(count_of(BS_PLAYER_LOADED), 1);
    const got *l = find_event(BS_PLAYER_LOADED);
    if (l)
        CHECK_INT(l->load_id, 2);
    CHECK_INT(count_of(BS_PLAYER_TIME_POS), 1);
    const got *t = find_event(BS_PLAYER_TIME_POS);
    if (t) {
        CHECK_NUM(t->number, 0.5, 0);
        CHECK_INT(t->load_id, 2);
    }
    /* B's end is the core's. */
    fake_mpv_push_end_file(2, MPV_END_FILE_REASON_EOF, 0);
    drain();
    CHECK_INT(count_of(BS_PLAYER_END_FILE), 1);
    const got *e = find_event(BS_PLAYER_END_FILE);
    if (e)
        CHECK_INT(e->load_id, 2);
    end();
}

/* UL-7 scenario 2 at quit: stop A, play B, stop B; A's END_FILE comes, B's
 * never (its read is blocked). The wait must not take A's end as B's, or
 * mpv_terminate_destroy would block on B's read. */
static void test_quit_with_two_stops_out_abandons_a_hung_second_file(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    port->stop(port->self);
    CHECK_INT(load("/films/b.mkv"), 0);
    fake_mpv_push_command_reply(load_reply(), 0, 2);
    fake_mpv_push_start_file(2);
    fake_mpv_push_playback_restart();
    drain();
    port->stop(port->self);
    fake_mpv_push_end_file(1, MPV_END_FILE_REASON_STOP, 0); /* A's, late */
    fake_mpv_core_hung(true);                                  /* B's read never returns */
    bs_mpv_player_destroy(player);
    player = NULL;
    CHECK_INT(fake_mpv.destroys, 0);
    CHECK_INT(fake_mpv.sync_calls_while_hung, 0);
    CHECK_CONTAINS(log_text, "at quit");
    end();
}

/* mpv's core quit by itself ([mpv] idle=no): the file the core waits on
 * ends as an error, under its id, and the handle is freed. */
static void test_mpv_quitting_by_itself_ends_the_file_the_core_waits_on(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    fake_mpv_push_shutdown();
    drain();
    const got *e = find_event(BS_PLAYER_END_FILE);
    CHECK(e != NULL);
    if (e) {
        CHECK_INT(e->end_reason, BS_PLAYER_END_ERROR);
        CHECK_STR(e->text, "mpv quit");
        CHECK_INT(e->load_id, 1);
    }
    CHECK_INT(fake_mpv.destroys, 1);
    /* After a stop it owes nothing. */
    play("/films/b.mkv", 1);
    CHECK_INT(fake_mpv.creates, 2);
    port->stop(port->self);
    size_t ends = count_of(BS_PLAYER_END_FILE);
    fake_mpv_push_shutdown();
    drain();
    CHECK_INT(count_of(BS_PLAYER_END_FILE), ends);
    end();
}

/* Ticket 260: what mpv confirms of its pause is logged, one line per real
 * change. The value mpv sends when the property is first observed is not a
 * change, whichever it is, and neither is the same value again. */
static void test_pause_changes_mpv_confirms_are_logged_once_each(void)
{
    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    fake_mpv_push_flag("pause", false); /* the value on observing */
    drain();
    CHECK_INT(log_lines_with("pause confirmed"), 0);
    fake_mpv_push_flag("pause", true);
    drain();
    CHECK_INT(log_lines_with("mpv: pause confirmed yes"), 1);
    fake_mpv_push_flag("pause", true); /* the same again */
    drain();
    CHECK_INT(log_lines_with("pause confirmed"), 1);
    fake_mpv_push_flag("pause", false);
    drain();
    CHECK_INT(log_lines_with("mpv: pause confirmed no"), 1);
    CHECK_INT(log_lines_with("pause confirmed"), 2);
    end();

    begin(BS_LOG_INFO);
    play("/films/a.mkv", 1);
    fake_mpv_push_flag("pause", true); /* observed while loaded paused */
    drain();
    CHECK_INT(log_lines_with("pause confirmed"), 0);
    fake_mpv_push_flag("pause", false);
    drain();
    CHECK_INT(log_lines_with("mpv: pause confirmed no"), 1);
    CHECK_INT(log_lines_with("pause confirmed"), 1);
    end();
}

int main(void)
{
    RUN(test_stats_are_read_asynchronously_and_reach_the_core_once);
    RUN(test_stats_for_a_file_that_ended_are_dropped);
    RUN(test_a_file_loads_and_reports_its_first_frame);
    RUN(test_preload_opens_the_library_and_starts_no_mpv);
    RUN(test_time_pos_reaches_the_core_only_for_the_current_file);
    RUN(test_after_a_stop_nothing_of_the_file_reaches_the_core);
    RUN(test_a_refused_loadfile_is_an_end_with_an_error);
    RUN(test_a_stuck_stop_is_abandoned_at_the_next_load);
    RUN(test_a_load_on_a_handle_whose_stop_is_out_makes_no_synchronous_call);
    RUN(test_the_drain_makes_no_synchronous_call_outside_a_first_frame);
    RUN(test_the_cache_line_is_logged_once_per_mpv);
    RUN(test_the_audio_out_line_waits_for_its_two_replies);
    RUN(test_the_interop_follows_the_hwdec);
    RUN(test_the_first_frame_line_uses_the_observed_hwdec);
    RUN(test_the_first_frame_reads_are_exactly_six);
    RUN(test_load_stop_load_before_any_event_is_read);
    RUN(test_quit_with_two_stops_out_abandons_a_hung_second_file);
    RUN(test_mpv_quitting_by_itself_ends_the_file_the_core_waits_on);
    RUN(test_pause_changes_mpv_confirms_are_logged_once_each);
    RUN(test_an_hdr10_file_goes_out_as_hdr10_with_its_metadata);
    RUN(test_frames_and_tag_follow_what_mpv_confirmed);
    RUN(test_an_overtaken_target_reply_is_ignored);
    RUN(test_a_desktop_in_sdr_keeps_todays_clip);
    RUN(test_reapplying_the_same_decision_sends_nothing);
    RUN(test_the_titles_choice_turns_it_off_and_on_live);
    RUN(test_an_8_bit_window_or_no_tag_stays_sdr);
    RUN(test_a_refused_description_goes_back_to_sdr);
    RUN(test_an_sdr_file_on_an_hdr_desktop_stays_sdr);
    return test_report();
}
