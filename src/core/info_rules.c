/* The Info Panel's rows; see info_rules.h. */
#include "core/info_rules.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/track_rules.h"
#include "core/util.h"

#define SEP " \xc2\xb7 " /* " · " */

static bool known(double v) { return isfinite(v) && v >= 0; }

/* Adds a piece to the row's value, after SEP when it isn't the first. */
static void add(bs_info_row *row, const char *fmt, ...) BS_PRINTF(2, 3);
static void add(bs_info_row *row, const char *fmt, ...)
{
    size_t len = strlen(row->value);
    if (len && len + sizeof SEP < sizeof row->value) {
        memcpy(row->value + len, SEP, sizeof SEP);
        len += sizeof SEP - 1;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(row->value + len, sizeof row->value - len, fmt, ap);
    va_end(ap);
}

/* Up to three decimals, without the trailing zeros: 23.976, 24, 59.94. */
static void decimals(double v, char *buf, size_t size)
{
    snprintf(buf, size, "%.3f", v);
    char *dot = strchr(buf, '.');
    if (!dot)
        return;
    char *end = buf + strlen(buf);
    while (end > dot + 1 && end[-1] == '0')
        *--end = 0;
    if (end == dot + 1)
        *dot = 0;
}

static void add_rate(bs_info_row *row, double bits)
{
    if (!(known(bits) && bits > 0))
        return;
    if (bits >= 1e6)
        add(row, "%.1f Mb/s", bits / 1e6);
    else
        add(row, "%.0f kb/s", bits / 1e3);
}

static bool has(const char *s) { return s && *s; }

static void upper(const char *s, char *buf, size_t size)
{
    size_t i = 0;
    for (; s[i] && i + 1 < size; i++)
        buf[i] = (char)toupper((unsigned char)s[i]);
    buf[i] = 0;
}

static void codec_name(const char *codec, char *buf, size_t size)
{
    static const struct {
        const char *mpv, *shown;
    } names[] = {
        {"h264", "H.264"}, {"hevc", "HEVC"}, {"av1", "AV1"}, {"vp9", "VP9"},
        {"mpeg2video", "MPEG-2"}, {"mpeg4", "MPEG-4"}, {"vc1", "VC-1"},
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (strcmp(codec, names[i].mpv) == 0) {
            snprintf(buf, size, "%s", names[i].shown);
            return;
        }
    }
    upper(codec, buf, size);
}

static const char *transfer_name(const char *t)
{
    if (strcmp(t, "pq") == 0)
        return "PQ";
    if (strcmp(t, "hlg") == 0)
        return "HLG";
    if (strcmp(t, "bt.1886") == 0)
        return "SDR (BT.1886)";
    if (strcmp(t, "srgb") == 0)
        return "sRGB";
    return t;
}

static bs_info_row *next_row(bs_info_row *out, size_t n, const char *label)
{
    bs_info_row *row = &out[n];
    snprintf(row->label, sizeof row->label, "%s", label);
    row->value[0] = 0;
    return row;
}

size_t bs_info_rows(const bs_player_stats *s, const bs_info_extra *x, bs_info_row out[BS_INFO_ROWS])
{
    size_t n = 0;
    char buf[64];
    bs_info_row *row;

    row = next_row(out, n, "Video");
    if (has(s->video_codec)) {
        codec_name(s->video_codec, buf, sizeof buf);
        add(row, "%s", buf);
    }
    if (s->width > 0 && s->height > 0)
        add(row, "%lld\xc3\x97%lld", (long long)s->width, (long long)s->height); /* × */
    if (x && x->content_fps > 0) {
        decimals(x->content_fps, buf, sizeof buf);
        add(row, "%s fps", buf);
    }
    add_rate(row, s->video_bitrate);
    n += row->value[0] != 0;

    row = next_row(out, n, "Decoder");
    if (has(s->hwdec))
        add(row, "%s", strcmp(s->hwdec, "no") == 0 ? "software" : s->hwdec);
    if (has(s->pixel_format))
        add(row, "%s", s->pixel_format);
    n += row->value[0] != 0;

    row = next_row(out, n, "Colour");
    if (has(s->transfer))
        add(row, "%s", transfer_name(s->transfer));
    if (has(s->primaries)) {
        upper(s->primaries, buf, sizeof buf);
        add(row, "%s", buf);
    }
    n += row->value[0] != 0;

    /* What goes out is always known: mpv renders PQ, or it doesn't. */
    row = next_row(out, n, "Output");
    if (s->hdr10_out) {
        add(row, "HDR10");
        if (s->mastering_nits)
            add(row, "mastering %u cd/m\xc2\xb2", s->mastering_nits); /* ² */
        if (s->max_cll)
            add(row, "MaxCLL %u", s->max_cll);
    } else if (has(s->sdr_why)) {
        add(row, "SDR, tone-mapped (%s)", s->sdr_why);
    } else {
        add(row, "SDR");
    }
    n++;

    row = next_row(out, n, "Display");
    if (known(s->display_fps) && s->display_fps > 0) {
        decimals(s->display_fps, buf, sizeof buf);
        add(row, "%s Hz", buf);
    }
    if (has(s->video_sync))
        add(row, "%s", s->video_sync);
    n += row->value[0] != 0;

    row = next_row(out, n, "Frames");
    if (s->dropped >= 0)
        add(row, "%lld dropped", (long long)s->dropped);
    if (s->decoder_dropped >= 0)
        add(row, "%lld dropped decoding", (long long)s->decoder_dropped);
    if (s->mistimed >= 0)
        add(row, "%lld mistimed", (long long)s->mistimed);
    n += row->value[0] != 0;

    row = next_row(out, n, "A/V sync");
    if (isfinite(s->avsync))
        add(row, "%+ld ms", lround(s->avsync * 1000.0)); /* no "-0" */
    n += row->value[0] != 0;

    row = next_row(out, n, "Audio");
    if (x && x->audio) {
        char *sound = bs_track_audio_sound(x->audio);
        add(row, "%s", sound);
        free(sound);
        char lang[BS_LANG_MAX];
        bs_lang_normalize(x->audio->lang, lang);
        const char *name = bs_lang_name(lang);
        if (strcmp(lang, "und") != 0)
            add(row, "%s", name ? name : lang);
    }
    add_rate(row, s->audio_bitrate);
    n += row->value[0] != 0;

    row = next_row(out, n, "Audio out");
    if (has(s->audio_out))
        add(row, "%s", s->audio_out);
    n += row->value[0] != 0;

    row = next_row(out, n, "Cache");
    if (known(s->cache_s))
        add(row, "%.0f s ahead", s->cache_s);
    if (known(s->cache_bytes))
        add(row, "%.0f MiB", s->cache_bytes / 1048576.0);
    if (known(s->cache_speed) && s->cache_speed > 0)
        add(row, "%.1f MB/s", s->cache_speed / 1e6);
    n += row->value[0] != 0;

    return n;
}
