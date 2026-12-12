/* The Info Panel's rows: a 4K HDR10 film with everything known, an SDR
 * file tone-mapped or not, software decoding, unknowns left out (whole
 * rows too) with no stray separators, and the number formats. Pure. */
#include <math.h>
#include <string.h>

#include "../test.h"
#include "core/info_rules.h"

static bs_player_stats unknown(void)
{
    return (bs_player_stats){
        .width = -1, .height = -1, .display_fps = NAN, .video_bitrate = NAN, .audio_bitrate = NAN,
        .dropped = -1, .decoder_dropped = -1, .mistimed = -1, .avsync = NAN,
        .cache_s = NAN, .cache_bytes = NAN, .cache_speed = NAN,
    };
}

static bs_player_stats hdr_film(void)
{
    bs_player_stats s = unknown();
    s.video_codec = "hevc";
    s.width = 3840, s.height = 2160;
    s.pixel_format = "p010";
    s.hwdec = "vaapi";
    s.transfer = "pq";
    s.primaries = "bt.2020";
    s.hdr10_out = true;
    s.mastering_nits = 1000;
    s.max_cll = 800;
    s.display_fps = 23.976023;
    s.video_sync = "audio";
    s.video_bitrate = 18240000;
    s.audio_bitrate = 4100000;
    s.dropped = 0, s.decoder_dropped = 0, s.mistimed = 2;
    s.avsync = 0.0031;
    s.audio_out = "pipewire \xc2\xb7 48000 Hz 7.1 (8 ch, floatp)";
    s.cache_s = 42.4;
    s.cache_bytes = 310.0 * 1048576;
    s.cache_speed = 12.43e6;
    return s;
}

static const bs_player_track atmos = {.id = 1, .audio = true, .lang = "eng", .codec = "truehd",
                                       .codec_profile = "Dolby TrueHD + Dolby Atmos", .channels = 8};

/* The value of the row labelled `label`, or NULL. */
static const char *row(const bs_info_row *rows, size_t n, const char *label)
{
    for (size_t i = 0; i < n; i++)
        if (strcmp(rows[i].label, label) == 0)
            return rows[i].value;
    return NULL;
}

static void test_a_4k_hdr10_film_has_every_row(void)
{
    bs_player_stats s = hdr_film();
    bs_info_row rows[BS_INFO_ROWS];
    size_t n = bs_info_rows(&s, &(bs_info_extra){.content_fps = 23.976, .audio = &atmos}, rows);
    CHECK_INT(n, 10);
    CHECK_STR(rows[0].label, "Video");
    CHECK_STR(row(rows, n, "Video"), "HEVC · 3840×2160 · 23.976 fps · 18.2 Mb/s");
    CHECK_STR(row(rows, n, "Decoder"), "vaapi · p010");
    CHECK_STR(row(rows, n, "Colour"), "PQ · BT.2020");
    CHECK_STR(row(rows, n, "Output"), "HDR10 · mastering 1000 cd/m² · MaxCLL 800");
    CHECK_STR(row(rows, n, "Display"), "23.976 Hz · audio");
    CHECK_STR(row(rows, n, "Frames"), "0 dropped · 0 dropped decoding · 2 mistimed");
    CHECK_STR(row(rows, n, "A/V sync"), "+3 ms");
    CHECK_STR(row(rows, n, "Audio"), "TrueHD Atmos 7.1 · English · 4.1 Mb/s");
    CHECK_STR(row(rows, n, "Audio out"), "pipewire · 48000 Hz 7.1 (8 ch, floatp)");
    CHECK_STR(row(rows, n, "Cache"), "42 s ahead · 310 MiB · 12.4 MB/s");
    CHECK_STR(rows[n - 1].label, "Cache");
}

/* An HDR source sent as SDR says why; an SDR source says SDR. */
static void test_the_output_row_says_why_hdr_went_out_as_sdr(void)
{
    bs_player_stats s = hdr_film();
    s.hdr10_out = false;
    s.sdr_why = "desktop SDR";
    bs_info_row rows[BS_INFO_ROWS];
    size_t n = bs_info_rows(&s, NULL, rows);
    CHECK_STR(row(rows, n, "Output"), "SDR, tone-mapped (desktop SDR)");
    s.sdr_why = NULL;
    s.transfer = "bt.1886";
    s.primaries = "bt.709";
    n = bs_info_rows(&s, NULL, rows);
    CHECK_STR(row(rows, n, "Output"), "SDR");
    CHECK_STR(row(rows, n, "Colour"), "SDR (BT.1886) · BT.709");
}

static void test_software_decoding_and_other_codecs_are_named(void)
{
    bs_player_stats s = unknown();
    s.hwdec = "no";
    s.pixel_format = "yuv420p";
    s.video_codec = "h264";
    bs_info_row rows[BS_INFO_ROWS];
    size_t n = bs_info_rows(&s, NULL, rows);
    CHECK_STR(row(rows, n, "Decoder"), "software · yuv420p");
    CHECK_STR(row(rows, n, "Video"), "H.264");
    s.video_codec = "prores";
    n = bs_info_rows(&s, NULL, rows);
    CHECK_STR(row(rows, n, "Video"), "PRORES");
}

/* Nothing known: only the Output row, which is always known. */
static void test_unknown_rows_are_left_out_whole(void)
{
    bs_player_stats s = unknown();
    bs_info_row rows[BS_INFO_ROWS];
    size_t n = bs_info_rows(&s, NULL, rows);
    CHECK_INT(n, 1);
    CHECK_STR(rows[0].label, "Output");
    CHECK_STR(rows[0].value, "SDR");
}

static void test_unknown_parts_leave_no_stray_separators(void)
{
    bs_player_stats s = unknown();
    s.video_bitrate = 950000; /* only the bitrate */
    s.mistimed = 0;
    s.cache_speed = 0; /* nothing being read: left out */
    s.cache_s = 0.4;
    bs_info_row rows[BS_INFO_ROWS];
    size_t n = bs_info_rows(&s, &(bs_info_extra){0}, rows);
    CHECK_STR(row(rows, n, "Video"), "950 kb/s");
    CHECK_STR(row(rows, n, "Frames"), "0 mistimed");
    CHECK_STR(row(rows, n, "Cache"), "0 s ahead");
    CHECK(row(rows, n, "Audio") == NULL);
    CHECK(row(rows, n, "A/V sync") == NULL);
}

static void test_rates_and_sync_are_rounded(void)
{
    bs_player_stats s = unknown();
    s.display_fps = 60.0;
    s.avsync = -0.0004; /* rounds to 0: no "-0" */
    bs_info_row rows[BS_INFO_ROWS];
    size_t n = bs_info_rows(&s, &(bs_info_extra){.content_fps = 25}, rows);
    CHECK_STR(row(rows, n, "Display"), "60 Hz");
    CHECK_STR(row(rows, n, "Video"), "25 fps");
    CHECK_STR(row(rows, n, "A/V sync"), "+0 ms");
    s.avsync = -0.0421;
    s.display_fps = 59.94;
    n = bs_info_rows(&s, NULL, rows);
    CHECK_STR(row(rows, n, "A/V sync"), "-42 ms");
    CHECK_STR(row(rows, n, "Display"), "59.94 Hz");
}

/* An "und" audio track: its sound without a language. */
static void test_an_untagged_audio_track_has_no_language(void)
{
    bs_player_stats s = unknown();
    bs_player_track t = {.id = 2, .audio = true, .lang = "und", .codec = "ac3", .channels = 6};
    bs_info_row rows[BS_INFO_ROWS];
    size_t n = bs_info_rows(&s, &(bs_info_extra){.audio = &t}, rows);
    CHECK_STR(row(rows, n, "Audio"), "Dolby Digital 5.1");
}

int main(void)
{
    RUN(test_a_4k_hdr10_film_has_every_row);
    RUN(test_the_output_row_says_why_hdr_went_out_as_sdr);
    RUN(test_software_decoding_and_other_codecs_are_named);
    RUN(test_unknown_rows_are_left_out_whole);
    RUN(test_unknown_parts_leave_no_stray_separators);
    RUN(test_rates_and_sync_are_rounded);
    RUN(test_an_untagged_audio_track_has_no_language);
    return test_report();
}
