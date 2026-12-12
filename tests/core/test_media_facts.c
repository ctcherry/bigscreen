/* Media Facts: the badges, details line and Episode row line from what
 * Radarr and Sonarr measured, with unknowns left out; resolution classes
 * for wide and 4:3 files; the labels for codecs, dynamic ranges and channel
 * counts; the average bitrate from the size and running time. Pure. */
#include <string.h>

#include "../test.h"
#include "core/media_facts.h"

static bs_media_facts remux(void)
{
    return (bs_media_facts){
        .measured = true,
        .width = 3840,
        .height = 2160,
        .range = (char *)"HDR10",
        .video_codec = (char *)"HEVC",
        .bit_depth = 10,
        .audio_codec = (char *)"TrueHD Atmos",
        .channels = 7.1,
        .audio_tracks = 20,
        .subtitle_tracks = 27,
        .size = 63470LL * 1024 * 1024,
        .runtime_s = 2 * 3600 + 16 * 60 + 18,
    };
}

static const char *badges(const bs_media_facts *f, int *n)
{
    static char out[BS_MEDIA_BADGES][BS_MEDIA_BADGE_SIZE];
    static char joined[256];
    *n = bs_media_badges(f, out);
    joined[0] = 0;
    for (int i = 0; i < *n; i++) {
        if (i)
            strcat(joined, "|");
        strcat(joined, out[i]);
    }
    return joined;
}

static const char *details(const bs_media_facts *f)
{
    static char buf[256];
    bs_media_details(f, buf, sizeof buf);
    return buf;
}

static const char *row(const bs_media_facts *f)
{
    static char buf[128];
    bs_media_short(f, buf, sizeof buf);
    return buf;
}

static void test_a_4k_remux_has_every_fact(void)
{
    bs_media_facts f = remux();
    int n;
    CHECK_STR(badges(&f, &n), "4K|HDR10|TrueHD Atmos 7.1");
    CHECK_INT(n, 3);
    CHECK_STR(details(&f), "HEVC 10-bit · 20 audio tracks · 27 subtitles · 62 GB · 65 Mb/s");
    CHECK_STR(row(&f), "4K · HDR10 · Atmos");
}

static void test_a_plain_episode(void)
{
    bs_media_facts f = {.measured = true, .width = 1280, .height = 720, .range = (char *)"", .video_codec = (char *)"x264",
                        .bit_depth = 8, .audio_codec = (char *)"AC3", .channels = 5.1, .audio_tracks = 1,
                        .size = 1200LL * 1024 * 1024, .runtime_s = 46 * 60 + 35};
    int n;
    CHECK_STR(badges(&f, &n), "720p|Dolby Digital 5.1"); /* SDR has no badge */
    CHECK_STR(details(&f), "H.264 · 1.2 GB · 3.6 Mb/s");   /* one track: no count; 8-bit: unsaid */
    CHECK_STR(row(&f), "720p · 5.1");
}

static void test_no_mediainfo_shows_only_the_size_and_no_file_nothing(void)
{
    bs_media_facts f = {.size = 700LL * 1024 * 1024, .runtime_s = 0};
    int n;
    CHECK_STR(badges(&f, &n), "");
    CHECK_INT(n, 0);
    CHECK_STR(details(&f), "700 MB"); /* no running time: no bitrate */
    CHECK_STR(row(&f), "");
    bs_media_facts none = {0};
    CHECK_STR(details(&none), "");
    CHECK_STR(row(&none), "");
}

static void test_unknown_parts_leave_no_stray_separators(void)
{
    bs_media_facts f = {.measured = true, .channels = 2, .subtitle_tracks = 1};
    int n;
    CHECK_STR(badges(&f, &n), "Stereo");
    CHECK_STR(details(&f), "1 subtitle");
    CHECK_STR(row(&f), "Stereo");
}

static void test_wide_and_narrow_files_keep_their_class(void)
{
    struct {
        int w, h;
        const char *label;
    } cases[] = {
        {3840, 1600, "4K"},  {3832, 1600, "4K"},   {1920, 800, "1080p"}, {1910, 1070, "1080p"}, {1440, 1080, "1080p"},
        {960, 720, "720p"},  {1280, 536, "720p"},  {1280, 718, "720p"},  {720, 576, "SD"},      {634, 480, "SD"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        bs_media_facts f = {.measured = true, .width = cases[i].w, .height = cases[i].h};
        CHECK_STR(row(&f), cases[i].label);
    }
}

static void test_dynamic_ranges_are_named(void)
{
    const char *from[] = {"HDR10", "HDR10Plus", "DV HDR10", "DV HDR10Plus", "DV", "HLG", "PQ"};
    const char *to[] = {"HDR10", "HDR10+", "DV HDR10", "DV HDR10+", "Dolby Vision", "HLG", "HDR"};
    for (size_t i = 0; i < sizeof from / sizeof from[0]; i++) {
        bs_media_facts f = {.measured = true, .range = (char *)from[i]};
        CHECK_STR(row(&f), to[i]);
    }
}

static void test_codecs_and_channels_are_named(void)
{
    struct {
        const char *codec;
        double ch;
        const char *badge, *row;
    } cases[] = {
        {"EAC3", 5.1, "DD+ 5.1", "5.1"},          {"EAC3 Atmos", 7.1, "DD+ Atmos 7.1", "Atmos"},
        {"DTS-HD MA", 7.1, "DTS-HD MA 7.1", "7.1"}, {"DTS-X", 7.1, "DTS:X 7.1", "DTS:X"},
        {"AAC", 2, "AAC Stereo", "Stereo"},       {"AAC", 1, "AAC Mono", "Mono"},
        {"PCM", 12, "PCM 12 ch", "12 ch"},        {"FLAC", 6, "FLAC 5.1", "5.1"},
        {"Opus", 0, "Opus", ""},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        bs_media_facts f = {.measured = true, .audio_codec = (char *)cases[i].codec, .channels = cases[i].ch};
        int n;
        CHECK_STR(badges(&f, &n), cases[i].badge);
        CHECK_STR(row(&f), cases[i].row);
    }
    bs_media_facts huge = {.measured = true, .channels = 1e12};
    CHECK_STR(row(&huge), ""); /* no channel count that large */
    bs_media_facts v = {.measured = true, .video_codec = (char *)"XviD", .bit_depth = 8};
    CHECK_STR(details(&v), "XviD");
    bs_media_facts odd = {.measured = true, .video_codec = (char *)"Something", .bit_depth = 12};
    CHECK_STR(details(&odd), "Something 12-bit"); /* unknown names pass through */
}

static void test_sizes_and_bitrates_round_by_magnitude(void)
{
    bs_media_facts f = {.size = 110978LL * 1024 * 1024, .runtime_s = 2 * 3600 + 48 * 60 + 18};
    CHECK_STR(details(&f), "108 GB · 92 Mb/s");
    bs_media_facts small = {.size = 400LL * 1024 * 1024, .runtime_s = 22 * 60};
    CHECK_STR(details(&small), "400 MB · 2.5 Mb/s");
}

static void test_parsing(void)
{
    int w, h;
    CHECK(bs_media_parse_resolution("1920x1080", &w, &h));
    CHECK_INT(w, 1920);
    CHECK_INT(h, 1080);
    CHECK(!bs_media_parse_resolution("1920x", &w, &h));
    CHECK(!bs_media_parse_resolution("", &w, &h));
    CHECK(!bs_media_parse_resolution(NULL, &w, &h));
    CHECK(!bs_media_parse_resolution("1920x1080p", &w, &h));
    CHECK_INT(w, 0);
    CHECK_INT(bs_media_parse_runtime("2:16:18"), 8178);
    CHECK_INT(bs_media_parse_runtime("46:35"), 2795);
    CHECK_INT(bs_media_parse_runtime("0:45"), 45);
    CHECK_INT(bs_media_parse_runtime("46:75"), 0);
    CHECK_INT(bs_media_parse_runtime("soon"), 0);
    CHECK_INT(bs_media_parse_runtime("46:35garbage"), 0);
    CHECK_INT(bs_media_parse_runtime("46:35:"), 0);
    CHECK_INT(bs_media_parse_runtime("1:02:03x"), 0);
    CHECK_INT(bs_media_parse_runtime("1000000:00:00"), 0);
    CHECK_INT(bs_media_parse_runtime("999:00:00"), 999 * 3600);
    CHECK_INT(bs_media_parse_runtime("-1:30"), 0);
    CHECK_INT(bs_media_parse_runtime(NULL), 0);
    CHECK_INT(bs_media_count_list("eng/ger/jpn"), 3);
    CHECK_INT(bs_media_count_list("eng"), 1);
    CHECK_INT(bs_media_count_list(""), 0);
    CHECK_INT(bs_media_count_list(NULL), 0);
}

int main(void)
{
    RUN(test_a_4k_remux_has_every_fact);
    RUN(test_a_plain_episode);
    RUN(test_no_mediainfo_shows_only_the_size_and_no_file_nothing);
    RUN(test_unknown_parts_leave_no_stray_separators);
    RUN(test_wide_and_narrow_files_keep_their_class);
    RUN(test_dynamic_ranges_are_named);
    RUN(test_codecs_and_channels_are_named);
    RUN(test_sizes_and_bitrates_round_by_magnitude);
    RUN(test_parsing);
    return test_report();
}
