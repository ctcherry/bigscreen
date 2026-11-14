/* The HDMI ELD's line for the playback log (src/ui/hdmi_eld.c, ticket 52),
 * from ALSA's /proc/asound/card<N>/eld#<codec>.<pin> text. */
#include "../test.h"
#include "ui/hdmi_eld.h"

/* As the kernel's hda_eld.c prints it for an AVR (tabs between). */
static const char avr[] = "monitor_present\t\t1\n"
                          "eld_valid\t\t1\n"
                          "monitor_name\t\tKYREL-AVR\n"
                          "connection_type\t\tHDMI\n"
                          "eld_version\t\t[0x2] CEA-861D or below\n"
                          "speakers\t\t[0x4f] FL/FR LFE FC RL/RR RLC/RRC\n"
                          "sad_count\t\t3\n"
                          "sad0_coding_type\t[0x1] LPCM\n"
                          "sad0_channels\t\t8\n"
                          "sad0_rates\t\t[0x1ee0] 32000 44100 48000 88200 96000 176400 192000\n"
                          "sad1_coding_type\t[0x2] AC-3\n"
                          "sad1_channels\t\t8\n"
                          "sad2_coding_type\t[0x1] LPCM\n"
                          "sad2_channels\t\t2\n";

static void test_an_avr_gives_its_name_speakers_and_lpcm_channels(void)
{
    char out[256];
    CHECK(bs_hdmi_eld_summary(avr, out, sizeof out));
    CHECK_STR(out, "KYREL-AVR, speakers [0x4f] FL/FR LFE FC RL/RR RLC/RRC, LPCM up to 8 ch");
}

static void test_nothing_connected_is_no_line(void)
{
    char out[64] = "x";
    CHECK(!bs_hdmi_eld_summary("monitor_present\t\t0\neld_valid\t\t0\ncodec_pin_nid\t\t0x5\n", out, sizeof out));
    CHECK_STR(out, "");
}

static void test_a_stereo_tv_without_a_name(void)
{
    char out[128];
    CHECK(bs_hdmi_eld_summary("eld_valid 1\nspeakers [0x1] FL/FR\nsad0_coding_type [0x1] LPCM\nsad0_channels 2\n", out,
                              sizeof out));
    CHECK_STR(out, "(no name), speakers [0x1] FL/FR, LPCM up to 2 ch");
}

static void test_a_short_buffer_is_cut_not_overrun(void)
{
    char out[12];
    CHECK(bs_hdmi_eld_summary(avr, out, sizeof out));
    CHECK_STR(out, "KYREL-AVR, ");
}

/* Fuzz finding (tools/fuzz.sh hdmi_eld, ticket 63): a "sad" line with no
 * number after it read its index from the next line (strtol skips the line
 * end as white space), then measured that line's rest against its own
 * length, which wrapped: a heap overread. The text sits in a larger buffer
 * so the old overread stays inside it and the wrong LPCM shows instead. */
static void test_a_sad_line_without_its_number_is_skipped(void)
{
    char text[256] = "eld_valid 1\nsad \n0_coding_type [0x1] LPCM\nsad0_channels 8\n";
    char out[128];
    CHECK(bs_hdmi_eld_summary(text, out, sizeof out));
    CHECK_STR(out, "(no name), speakers ?, no LPCM");
    /* The fuzzer's input, minimised. */
    CHECK(!bs_hdmi_eld_summary("sad\t\n1_coding_type\t", out, sizeof out));
}

int main(void)
{
    RUN(test_an_avr_gives_its_name_speakers_and_lpcm_channels);
    RUN(test_nothing_connected_is_no_line);
    RUN(test_a_stereo_tv_without_a_name);
    RUN(test_a_short_buffer_is_cut_not_overrun);
    RUN(test_a_sad_line_without_its_number_is_skipped);
    return test_report();
}
