/* The HDMI audio line (src/ui/hdmi_audio.c, ticket 261): the channel
 * names, ALSA's /proc status and hw_params text, the line from a fake
 * reader, and when it is taken and logged. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../test.h"
#include "ui/hdmi_audio.h"

/* As the kernel's pcm.c prints them. */
static const char status_running[] = "state: RUNNING\n"
                                     "owner_pid   : 2345\n"
                                     "trigger_time: 1234.567890123\n"
                                     "tstamp      : 1240.000000000\n"
                                     "delay       : 3072\n"
                                     "avail       : 1024\n"
                                     "avail_max   : 2048\n"
                                     "-----\n"
                                     "hw_ptr      : 123456\n"
                                     "appl_ptr    : 126528\n";
static const char hw_params_8ch[] = "access: MMAP_INTERLEAVED\n"
                                    "format: S32_LE\n"
                                    "subformat: STD\n"
                                    "channels: 8\n"
                                    "rate: 48000 (48000/1)\n"
                                    "period_size: 1024\n"
                                    "buffer_size: 4096\n";

static void test_channel_positions_have_alsas_names(void)
{
    CHECK_STR(bs_hdmi_chmap_name(0), "UNKNOWN");
    CHECK_STR(bs_hdmi_chmap_name(3), "FL");
    CHECK_STR(bs_hdmi_chmap_name(4), "FR");
    CHECK_STR(bs_hdmi_chmap_name(5), "RL");
    CHECK_STR(bs_hdmi_chmap_name(7), "FC");
    CHECK_STR(bs_hdmi_chmap_name(8), "LFE");
    CHECK_STR(bs_hdmi_chmap_name(9), "SL");
    CHECK_STR(bs_hdmi_chmap_name(10), "SR");
    CHECK_STR(bs_hdmi_chmap_name(14), "RLC");
    CHECK_STR(bs_hdmi_chmap_name(36), "BRC");
    CHECK(bs_hdmi_chmap_name(37) == NULL);
    CHECK(bs_hdmi_chmap_name(-1) == NULL);
    CHECK_STR(bs_hdmi_chmap_name(0x10000 | 3), "FL"); /* the phase-inverse flag aside */
}

static void test_the_status_says_whether_the_pcm_runs(void)
{
    char state[32] = "x";
    CHECK(!bs_hdmi_pcm_state("closed\n", state, sizeof state));
    CHECK_STR(state, "");
    CHECK(bs_hdmi_pcm_state(status_running, state, sizeof state));
    CHECK_STR(state, "RUNNING");
    CHECK(bs_hdmi_pcm_state("state: PREPARED\nowner_pid   : 1\n", state, sizeof state));
    CHECK_STR(state, "PREPARED");
    CHECK(!bs_hdmi_pcm_state("owner_pid   : 1\n", state, sizeof state));
}

static void test_hw_params_give_format_channels_and_rate(void)
{
    bs_hdmi_pcm_params p;
    CHECK(bs_hdmi_pcm_params_parse(hw_params_8ch, &p));
    CHECK_STR(p.format, "S32_LE"); /* not subformat's STD */
    CHECK_INT(p.channels, 8);
    CHECK_INT(p.rate, 48000);
    CHECK(!bs_hdmi_pcm_params_parse("closed\n", &p));
    CHECK_INT(p.channels, 0);
    CHECK(!bs_hdmi_pcm_params_parse("access: RW_INTERLEAVED\nformat: S16_LE\nrate: 44100 (44100/1)\n", &p));
    CHECK(!bs_hdmi_pcm_params_parse("format: S16_LE\nchannels: two\nrate: 44100 (44100/1)\n", &p));
}

/* ---- A fake reader ----------------------------------------------------------- */

#define FAKE_PCMS 4

static struct fake_pcm {
    int card, device;
    const char *info, *status, *hw_params;
    long map[BS_HDMI_MAP_MAX];
    int map_count; /* < 0: that errno, negated */
} pcms[FAKE_PCMS];
static size_t pcm_count;
static const char *eld_text; /* NULL: none */

static bool fake_elds(void *ctx, char *out, size_t size)
{
    snprintf(out, size, "%s", eld_text ? eld_text : "");
    return eld_text != NULL;
}

static size_t fake_pcms(void *ctx, int *cards, int *devices, size_t max)
{
    size_t n = pcm_count < max ? pcm_count : max;
    for (size_t i = 0; i < n; i++) {
        cards[i] = pcms[i].card;
        devices[i] = pcms[i].device;
    }
    return n;
}

static struct fake_pcm *find(int card, int device)
{
    for (size_t i = 0; i < pcm_count; i++)
        if (pcms[i].card == card && pcms[i].device == device)
            return &pcms[i];
    return NULL;
}

static bool fake_pcm_file(void *ctx, int card, int device, const char *name, char *buf, size_t size)
{
    struct fake_pcm *p = find(card, device);
    const char *text = !p                                   ? NULL
                       : strcmp(name, "info") == 0          ? p->info
                       : strcmp(name, "sub0/status") == 0    ? p->status
                       : strcmp(name, "sub0/hw_params") == 0 ? p->hw_params
                                                             : NULL;
    if (!text)
        return false;
    snprintf(buf, size, "%s", text);
    return true;
}

static int fake_chmap(void *ctx, int card, int device, long *map, size_t max)
{
    struct fake_pcm *p = find(card, device);
    if (!p)
        return -ENOENT;
    if (p->map_count < 0)
        return p->map_count;
    for (int i = 0; i < p->map_count && (size_t)i < max; i++)
        map[i] = p->map[i];
    return p->map_count;
}

static const bs_hdmi_audio_reader fake = {
    .elds = fake_elds, .pcms = fake_pcms, .pcm_file = fake_pcm_file, .chmap = fake_chmap};

static const char *AVR = "card0 eld#2.1: KYREL-AVR, speakers [0x4f] FL/FR LFE FC RL/RR RLC/RRC, LPCM up to 8 ch";

/* linuxbox: an analog PCM and three HDMI ones, HDMI 0 playing 7.1. */
static void fake_linuxbox(void)
{
    eld_text = AVR;
    pcm_count = 4;
    pcms[0] = (struct fake_pcm){0, 0, "card: 0\ndevice: 0\nid: ALC3266 Analog\n", "closed\n", "closed\n", {0}, 2};
    pcms[1] = (struct fake_pcm){0, 3, "card: 0\ndevice: 3\nid: HDMI 0\nname: HDMI 0\n", status_running,
                                hw_params_8ch, {3, 4, 7, 8, 5, 6, 9, 10}, 8};
    pcms[2] = (struct fake_pcm){0, 7, "id: HDMI 1\n", "closed\n", "closed\n", {0}, 8};
    pcms[3] = (struct fake_pcm){0, 8, "id: HDMI 2\n", "closed\n", "closed\n", {0}, 8};
}

static void test_the_line_names_the_running_pcm_its_format_and_its_map(void)
{
    fake_linuxbox();
    char out[1024];
    CHECK(bs_hdmi_audio_describe(&fake, "7.1(rear) (8 ch)", out, sizeof out));
    CHECK_STR(out, "ELD card0 eld#2.1: KYREL-AVR, speakers [0x4f] FL/FR LFE FC RL/RR RLC/RRC, LPCM up to 8 ch; "
                   "pcm card0 dev3 (HDMI 0) RUNNING 8 ch S32_LE 48000 Hz, map FL FR FC LFE RL RR SL SR; "
                   "mpv out 7.1(rear) (8 ch)");
}

static void test_a_stereo_pcm_shows_two_positions_of_eight(void)
{
    fake_linuxbox();
    pcms[1].hw_params = "format: S16_LE\nchannels: 2\nrate: 44100 (44100/1)\n";
    pcms[1].map[2] = pcms[1].map[3] = 0;
    char out[1024];
    bs_hdmi_audio_describe(&fake, "stereo (2 ch)", out, sizeof out);
    CHECK_CONTAINS(out, "RUNNING 2 ch S16_LE 44100 Hz, map FL FR; mpv out stereo (2 ch)");
}

static void test_what_cannot_be_read_is_said(void)
{
    fake_linuxbox();
    pcms[1].map_count = -EACCES;
    char out[1024];
    bs_hdmi_audio_describe(&fake, NULL, out, sizeof out);
    char want[160];
    snprintf(want, sizeof want, "8 ch S32_LE 48000 Hz, map: unreadable (%s); mpv out: closed", strerror(EACCES));
    CHECK_CONTAINS(out, want);

    pcms[1].map_count = 8;
    memset(pcms[1].map, 0, sizeof pcms[1].map);
    pcms[1].hw_params = NULL;
    bs_hdmi_audio_describe(&fake, NULL, out, sizeof out);
    CHECK_CONTAINS(out, "(HDMI 0) RUNNING, params unreadable, map: none set;");

    eld_text = NULL;
    pcms[1].status = "closed\n";
    CHECK(!bs_hdmi_audio_describe(&fake, "5.1 (6 ch)", out, sizeof out));
    CHECK_STR(out, "ELD none read; pcm: none open; mpv out 5.1 (6 ch)");

    pcm_count = 0;
    CHECK(!bs_hdmi_audio_describe(&fake, "5.1 (6 ch)", out, sizeof out));
    CHECK_STR(out, "ELD none read; pcm: none open; mpv out 5.1 (6 ch)");
}

static void test_a_running_hdmi_pcm_comes_before_others(void)
{
    fake_linuxbox();
    /* The analog one runs too, and HDMI 1 is only prepared. */
    pcms[0].status = status_running;
    pcms[0].hw_params = "format: S16_LE\nchannels: 2\nrate: 48000 (48000/1)\n";
    pcms[2].status = "state: PREPARED\n";
    char out[1024];
    bs_hdmi_audio_describe(&fake, NULL, out, sizeof out);
    CHECK_CONTAINS(out, "pcm card0 dev3 (HDMI 0) RUNNING");
    /* No HDMI one running: the running one, whatever it is. */
    pcms[1].status = "closed\n";
    CHECK(bs_hdmi_audio_describe(&fake, NULL, out, sizeof out));
    CHECK_CONTAINS(out, "pcm card0 dev0 (ALC3266 Analog) RUNNING 2 ch");
    /* None running: the open one, with its state. */
    pcms[0].status = "closed\n";
    CHECK(!bs_hdmi_audio_describe(&fake, NULL, out, sizeof out));
    CHECK_CONTAINS(out, "pcm card0 dev7 (HDMI 1) PREPARED");
}

/* ---- When it is taken and logged --------------------------------------------- */

#define S 1000000000LL

static void test_the_line_is_taken_a_little_after_play_and_logged_the_first_time(void)
{
    fake_linuxbox();
    bs_hdmi_audio_watch w = {0};
    char out[1200];
    CHECK(!bs_hdmi_audio_poll(&w, &fake, 10 * S, "7.1(rear) (8 ch)", 52, out, sizeof out)); /* not armed */
    bs_hdmi_audio_arm(&w, 10 * S);
    CHECK(!bs_hdmi_audio_poll(&w, &fake, 11 * S, "7.1(rear) (8 ch)", 52, out, sizeof out)); /* not yet */
    CHECK(bs_hdmi_audio_poll(&w, &fake, 12 * S, "7.1(rear) (8 ch)", 52, out, sizeof out));
    CHECK_STR(out, "ELD card0 eld#2.1: KYREL-AVR, speakers [0x4f] FL/FR LFE FC RL/RR RLC/RRC, LPCM up to 8 ch; "
                   "pcm card0 dev3 (HDMI 0) RUNNING 8 ch S32_LE 48000 Hz, map FL FR FC LFE RL RR SL SR; "
                   "mpv out 7.1(rear) (8 ch); switch 52 since boot");
    CHECK(!bs_hdmi_audio_poll(&w, &fake, 13 * S, "7.1(rear) (8 ch)", 52, out, sizeof out)); /* taken once */
}

static void test_only_a_change_other_than_the_count_is_logged_again(void)
{
    fake_linuxbox();
    bs_hdmi_audio_watch w = {0};
    char out[1200];
    bs_hdmi_audio_arm(&w, 0);
    CHECK(bs_hdmi_audio_poll(&w, &fake, 2 * S, "7.1(rear) (8 ch)", 52, out, sizeof out));
    /* The next Play, after another switch: the same but for the count. */
    bs_hdmi_audio_arm(&w, 100 * S);
    CHECK(!bs_hdmi_audio_poll(&w, &fake, 102 * S, "7.1(rear) (8 ch)", 53, out, sizeof out));
    CHECK_STR(out, "");
    /* The map changes: logged, with the count of then. */
    pcms[1].map[4] = 9;
    pcms[1].map[6] = 5;
    bs_hdmi_audio_arm(&w, 200 * S);
    CHECK(bs_hdmi_audio_poll(&w, &fake, 202 * S, "7.1(rear) (8 ch)", 54, out, sizeof out));
    CHECK_CONTAINS(out, "map FL FR FC LFE SL RR RL SR; mpv out 7.1(rear) (8 ch); switch 54 since boot");
    /* The ELD changes: logged. */
    eld_text = "card0 eld#2.1: KYREL-AVR, speakers [0x1] FL/FR, LPCM up to 2 ch";
    bs_hdmi_audio_arm(&w, 300 * S);
    CHECK(bs_hdmi_audio_poll(&w, &fake, 302 * S, "7.1(rear) (8 ch)", 55, out, sizeof out));
    CHECK_CONTAINS(out, "speakers [0x1] FL/FR, LPCM up to 2 ch;");
    /* mpv's layout changes (another film): logged. */
    bs_hdmi_audio_arm(&w, 400 * S);
    CHECK(bs_hdmi_audio_poll(&w, &fake, 402 * S, "5.1 (6 ch)", 55, out, sizeof out));
}

static void test_with_no_pcm_running_yet_it_tries_again_then_takes_it_as_it_is(void)
{
    fake_linuxbox();
    pcms[1].status = "closed\n"; /* PipeWire hasn't opened it yet */
    bs_hdmi_audio_watch w = {0};
    char out[1200];
    bs_hdmi_audio_arm(&w, 0);
    CHECK(!bs_hdmi_audio_poll(&w, &fake, 2 * S, "7.1(rear) (8 ch)", 1, out, sizeof out));
    pcms[1].status = status_running; /* now it has */
    CHECK(!bs_hdmi_audio_poll(&w, &fake, 3 * S, "7.1(rear) (8 ch)", 1, out, sizeof out)); /* the retry's wait */
    CHECK(bs_hdmi_audio_poll(&w, &fake, 4 * S, "7.1(rear) (8 ch)", 1, out, sizeof out));
    CHECK_CONTAINS(out, "RUNNING 8 ch");
    CHECK_CONTAINS(out, "; switch 1 since boot");

    /* Never running: after the tries, "none open" once. */
    pcms[1].status = "closed\n";
    bs_hdmi_audio_arm(&w, 100 * S);
    int logged = 0;
    char seen[1200] = "";
    for (int64_t t = 100 * S; t <= 120 * S; t += S / 2) {
        if (bs_hdmi_audio_poll(&w, &fake, t, NULL, 1, out, sizeof out)) {
            logged++;
            snprintf(seen, sizeof seen, "%s", out);
            CHECK(t == 106 * S); /* the third try */
        }
    }
    CHECK_INT(logged, 1);
    CHECK_CONTAINS(seen, "pcm: none open; mpv out: closed");
    CHECK_INT((int)w.due_ns, 0);
}

static void test_a_pause_before_it_is_due_takes_nothing(void)
{
    fake_linuxbox();
    bs_hdmi_audio_watch w = {0};
    char out[1200];
    bs_hdmi_audio_arm(&w, 0);
    bs_hdmi_audio_cancel(&w);
    CHECK(!bs_hdmi_audio_poll(&w, &fake, 10 * S, "7.1(rear) (8 ch)", 1, out, sizeof out));
}

static void test_the_count_off_or_zero(void)
{
    fake_linuxbox();
    bs_hdmi_audio_watch w = {0};
    char out[1200];
    bs_hdmi_audio_arm(&w, 0);
    CHECK(bs_hdmi_audio_poll(&w, &fake, 2 * S, "7.1(rear) (8 ch)", -1, out, sizeof out));
    CHECK(strstr(out, "since boot") == NULL);
    w = (bs_hdmi_audio_watch){0};
    bs_hdmi_audio_arm(&w, 0);
    CHECK(bs_hdmi_audio_poll(&w, &fake, 2 * S, "7.1(rear) (8 ch)", 0, out, sizeof out));
    CHECK_CONTAINS(out, "; no switch since boot");
}

/* No reader (Windows): nothing, and disarmed. */
static void test_no_reader_no_line(void)
{
    bs_hdmi_audio_watch w = {0};
    char out[1200];
    bs_hdmi_audio_arm(&w, 0);
    CHECK(!bs_hdmi_audio_poll(&w, NULL, 2 * S, "7.1(rear) (8 ch)", 3, out, sizeof out));
    CHECK_INT((int)w.due_ns, 0);
}

int main(void)
{
    RUN(test_channel_positions_have_alsas_names);
    RUN(test_the_status_says_whether_the_pcm_runs);
    RUN(test_hw_params_give_format_channels_and_rate);
    RUN(test_the_line_names_the_running_pcm_its_format_and_its_map);
    RUN(test_a_stereo_pcm_shows_two_positions_of_eight);
    RUN(test_what_cannot_be_read_is_said);
    RUN(test_a_running_hdmi_pcm_comes_before_others);
    RUN(test_the_line_is_taken_a_little_after_play_and_logged_the_first_time);
    RUN(test_only_a_change_other_than_the_count_is_logged_again);
    RUN(test_with_no_pcm_running_yet_it_tries_again_then_takes_it_as_it_is);
    RUN(test_a_pause_before_it_is_due_takes_nothing);
    RUN(test_the_count_off_or_zero);
    RUN(test_no_reader_no_line);
    return test_report();
}
