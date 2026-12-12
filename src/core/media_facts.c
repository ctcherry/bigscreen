#include "core/media_facts.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void bs_media_facts_clear(bs_media_facts *f)
{
    free(f->range);
    free(f->video_codec);
    free(f->audio_codec);
    *f = (bs_media_facts){0};
}

/* ---- Parsing --------------------------------------------------------------- */

bool bs_media_parse_resolution(const char *text, int *width, int *height)
{
    int w = 0, h = 0;
    char extra;
    *width = *height = 0;
    if (!text || sscanf(text, "%dx%d%c", &w, &h, &extra) != 2 || w <= 0 || h <= 0)
        return false;
    *width = w;
    *height = h;
    return true;
}

/* At most 999 hours: anything longer isn't a running time. */
#define RUNTIME_MAX_HOURS 999

int bs_media_parse_runtime(const char *text)
{
    int a = 0, b = 0, c = 0, end = -1;
    if (!text)
        return 0;
    /* The whole text, "h:mm:ss" or "m:ss", and nothing after it. */
    if (sscanf(text, "%d:%d:%d%n", &a, &b, &c, &end) == 3 && text[end] == 0) {
        if (a >= 0 && a <= RUNTIME_MAX_HOURS && b >= 0 && b < 60 && c >= 0 && c < 60)
            return a * 3600 + b * 60 + c;
        return 0;
    }
    end = -1;
    if (sscanf(text, "%d:%d%n", &a, &b, &end) == 2 && end >= 0 && text[end] == 0 && a >= 0 &&
        a <= RUNTIME_MAX_HOURS * 60 && b >= 0 && b < 60)
        return a * 60 + b;
    return 0;
}

int bs_media_count_list(const char *text)
{
    if (!text || !text[0])
        return 0;
    int n = 1;
    for (const char *p = text; *p; p++)
        n += *p == '/';
    return n;
}

/* ---- Labels ---------------------------------------------------------------- */

/* The resolution class. Wide (scope) films are short for their class and
 * 4:3 ones narrow, so either side reaching the class's size counts:
 * 3840x1600 is 4K, 1920x800 1080p, 960x720 720p. */
static const char *resolution_label(const bs_media_facts *f)
{
    int w = f->width, h = f->height;
    if (w <= 0 || h <= 0)
        return NULL;
    if (w >= 3200 || h >= 1800)
        return "4K";
    if (w >= 1800 || h >= 1000)
        return "1080p";
    if (w >= 1200 || h >= 700)
        return "720p";
    return "SD";
}

typedef struct label_map {
    const char *from, *to;
} label_map;

static const char *map_label(const label_map *map, size_t n, const char *value)
{
    for (size_t i = 0; i < n; i++)
        if (strcmp(map[i].from, value) == 0)
            return map[i].to;
    return value;
}

/* Dolby Vision with an HDR10 base layer plays as HDR10 (ADR 0014); DV
 * alone (profile 5) is named as it is, since it won't look right. */
static const char *range_label(const bs_media_facts *f)
{
    static const label_map map[] = {
        {"HDR10Plus", "HDR10+"},       {"DV HDR10", "DV HDR10"}, {"DV HDR10Plus", "DV HDR10+"},
        {"DV", "Dolby Vision"},        {"DV HLG", "DV HLG"},     {"DV SDR", "DV SDR"},
        {"PQ", "HDR"},
    };
    if (!f->range || !f->range[0])
        return NULL;
    return map_label(map, sizeof map / sizeof map[0], f->range);
}

static const char *video_codec_label(const bs_media_facts *f)
{
    static const label_map map[] = {
        {"x265", "HEVC"},  {"h265", "HEVC"},   {"HEVC", "HEVC"},   {"x264", "H.264"}, {"h264", "H.264"},
        {"AVC", "H.264"},  {"VC1", "VC-1"},    {"MPEG2", "MPEG-2"}, {"XviD", "XviD"},  {"DivX", "DivX"},
    };
    if (!f->video_codec || !f->video_codec[0])
        return NULL;
    return map_label(map, sizeof map / sizeof map[0], f->video_codec);
}

static const char *audio_codec_label(const bs_media_facts *f)
{
    static const label_map map[] = {
        {"EAC3", "DD+"},   {"EAC3 Atmos", "DD+ Atmos"}, {"AC3", "Dolby Digital"},
        {"DTS-X", "DTS:X"}, {"TrueHD Atmos", "TrueHD Atmos"},
    };
    if (!f->audio_codec || !f->audio_codec[0])
        return NULL;
    return map_label(map, sizeof map / sizeof map[0], f->audio_codec);
}

/* "7.1", "5.1", "Stereo", "Mono"; a count the layouts don't name, "12 ch". */
static bool channels_label(const bs_media_facts *f, char *buf, size_t size)
{
    double c = f->channels;
    if (!(c > 0 && c <= 64)) /* also NaN: no layout has more */
        return false;
    double whole = floor(c);
    if (c - whole > 0.05)
        snprintf(buf, size, "%.1f", c);
    else if (whole == 1)
        snprintf(buf, size, "Mono");
    else if (whole == 2)
        snprintf(buf, size, "Stereo");
    else if (whole == 6)
        snprintf(buf, size, "5.1");
    else if (whole == 8)
        snprintf(buf, size, "7.1");
    else
        snprintf(buf, size, "%d ch", (int)whole);
    return true;
}

static void append(char *buf, size_t size, const char *part)
{
    if (!part || !part[0] || size == 0)
        return;
    size_t len = strlen(buf);
    if (len)
        snprintf(buf + len, size - len, " · %s", part);
    else
        snprintf(buf, size, "%s", part);
}

/* ---- The three forms -------------------------------------------------------- */

int bs_media_badges(const bs_media_facts *f, char out[BS_MEDIA_BADGES][BS_MEDIA_BADGE_SIZE])
{
    int n = 0;
    if (!f->measured)
        return 0;
    const char *res = resolution_label(f), *range = range_label(f), *codec = audio_codec_label(f);
    if (res)
        snprintf(out[n++], BS_MEDIA_BADGE_SIZE, "%s", res);
    if (range)
        snprintf(out[n++], BS_MEDIA_BADGE_SIZE, "%s", range);
    char ch[16];
    bool have_ch = channels_label(f, ch, sizeof ch);
    if (codec && have_ch)
        snprintf(out[n++], BS_MEDIA_BADGE_SIZE, "%s %s", codec, ch);
    else if (codec || have_ch)
        snprintf(out[n++], BS_MEDIA_BADGE_SIZE, "%s", codec ? codec : ch);
    return n;
}

static void size_label(int64_t bytes, char *buf, size_t size)
{
    double gb = (double)bytes / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 10)
        snprintf(buf, size, "%.0f GB", gb);
    else if (gb >= 1)
        snprintf(buf, size, "%.1f GB", gb);
    else
        snprintf(buf, size, "%.0f MB", (double)bytes / (1024.0 * 1024.0));
}

void bs_media_details(const bs_media_facts *f, char *buf, size_t size)
{
    char part[64];
    buf[0] = 0;
    if (f->measured) {
        const char *codec = video_codec_label(f);
        if (codec && f->bit_depth > 8)
            snprintf(part, sizeof part, "%s %d-bit", codec, f->bit_depth);
        else
            snprintf(part, sizeof part, "%s", codec ? codec : "");
        append(buf, size, part);
        if (f->audio_tracks > 1) {
            snprintf(part, sizeof part, "%d audio tracks", f->audio_tracks);
            append(buf, size, part);
        }
        if (f->subtitle_tracks > 0) {
            snprintf(part, sizeof part, "%d subtitle%s", f->subtitle_tracks, f->subtitle_tracks == 1 ? "" : "s");
            append(buf, size, part);
        }
    }
    if (f->size > 0) {
        size_label(f->size, part, sizeof part);
        append(buf, size, part);
        if (f->runtime_s >= 60) {
            double mbps = (double)f->size * 8.0 / f->runtime_s / 1e6;
            snprintf(part, sizeof part, mbps < 10 ? "%.1f Mb/s" : "%.0f Mb/s", mbps);
            append(buf, size, part);
        }
    }
}

void bs_media_short(const bs_media_facts *f, char *buf, size_t size)
{
    buf[0] = 0;
    if (!f->measured)
        return;
    append(buf, size, resolution_label(f));
    append(buf, size, range_label(f));
    /* The sound in a word: Atmos (or DTS:X) when it is, else the channels. */
    const char *codec = audio_codec_label(f);
    char ch[16];
    if (codec && strstr(codec, "Atmos"))
        append(buf, size, "Atmos");
    else if (codec && strcmp(codec, "DTS:X") == 0)
        append(buf, size, codec);
    else if (channels_label(f, ch, sizeof ch))
        append(buf, size, ch);
}
