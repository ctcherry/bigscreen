/* The HDMI audio line's rules; see hdmi_audio.h. Pure. */
#include "ui/hdmi_audio.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"

/* The kernel's SNDRV_CHMAP_* order (sound/asound.h; hdmi_audio_linux.c
 * checks the two agree). */
static const char *const chmap_names[] = {
    "UNKNOWN", "NA",  "MONO", "FL",  "FR",  "RL",  "RR",  "FC",   "LFE",  "SL",  "SR",  "RC",  "FLC",
    "FRC",     "RLC", "RRC",  "FLW", "FRW", "FLH", "FCH", "FRH",  "TC",   "TFL", "TFR", "TFC", "TRL",
    "TRR",     "TRC", "TFLC", "TFRC", "TSL", "TSR", "LLFE", "RLFE", "BC",  "BLC", "BRC",
};
#define CHMAP_POSITION_MASK 0xffff

const char *bs_hdmi_chmap_name(long position)
{
    long p = position & CHMAP_POSITION_MASK;
    if (position < 0 || (size_t)p >= sizeof chmap_names / sizeof chmap_names[0])
        return NULL;
    return chmap_names[p];
}

/* The value after "<key>:" on a line of its own, trimmed; false if none. */
static bool field(const char *text, const char *key, char *out, size_t size)
{
    size_t klen = strlen(key);
    for (const char *line = text; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
        if (strncmp(line, key, klen) != 0)
            continue;
        const char *v = line + klen;
        while (*v == ' ' || *v == '\t')
            v++;
        if (*v != ':')
            continue;
        v++;
        while (*v == ' ' || *v == '\t')
            v++;
        size_t n = strcspn(v, "\r\n");
        while (n && (v[n - 1] == ' ' || v[n - 1] == '\t'))
            n--;
        if (!n || n >= size)
            return false;
        memcpy(out, v, n);
        out[n] = '\0';
        return true;
    }
    return false;
}

static bool closed(const char *text) { return strncmp(text, "closed", 6) == 0; }

bool bs_hdmi_pcm_state(const char *status, char *state, size_t size)
{
    if (size)
        state[0] = '\0';
    if (closed(status) || !field(status, "state", state, size)) {
        if (size)
            state[0] = '\0';
        return false;
    }
    return true;
}

static bool parse_unsigned(const char *s, unsigned *out)
{
    if (*s < '0' || *s > '9')
        return false;
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (v > 1000000000UL || (*end && *end != ' '))
        return false;
    *out = (unsigned)v;
    return true;
}

bool bs_hdmi_pcm_params_parse(const char *hw_params, bs_hdmi_pcm_params *out)
{
    *out = (bs_hdmi_pcm_params){0};
    char channels[32], rate[48];
    if (closed(hw_params) || !field(hw_params, "format", out->format, sizeof out->format) ||
        !field(hw_params, "channels", channels, sizeof channels) || !field(hw_params, "rate", rate, sizeof rate) ||
        !parse_unsigned(channels, &out->channels) || !parse_unsigned(rate, &out->rate)) {
        *out = (bs_hdmi_pcm_params){0};
        return false;
    }
    return true;
}

/* Appends to out (always terminated, cut at size). */
static void add(char *out, size_t size, size_t *len, const char *fmt, ...) BS_PRINTF(4, 5);
static void add(char *out, size_t size, size_t *len, const char *fmt, ...)
{
    if (*len >= size)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *len, size - *len, fmt, ap);
    va_end(ap);
    if (n > 0)
        *len = *len + (size_t)n < size ? *len + (size_t)n : size - 1;
}

/* The channel map: as many positions as the PCM has channels. */
static void add_map(const bs_hdmi_audio_reader *r, int card, int device, unsigned channels, char *out, size_t size,
                    size_t *len)
{
    long map[BS_HDMI_MAP_MAX];
    int n = r->chmap ? r->chmap(r->ctx, card, device, map, BS_HDMI_MAP_MAX) : -ENOSYS;
    if (n < 0) {
        add(out, size, len, ", map: unreadable (%s)", strerror(-n));
        return;
    }
    size_t shown = (size_t)n;
    if (channels && channels < shown)
        shown = channels;
    bool any = false;
    for (size_t i = 0; i < shown; i++)
        any = any || map[i] != 0;
    if (!any) {
        add(out, size, len, ", map: none set");
        return;
    }
    add(out, size, len, ", map");
    for (size_t i = 0; i < shown; i++) {
        const char *name = bs_hdmi_chmap_name(map[i]);
        if (name && (map[i] & ~(long)CHMAP_POSITION_MASK) == 0)
            add(out, size, len, " %s", name);
        else
            add(out, size, len, " #%ld", map[i]);
    }
}

#define MAX_PCMS 32

bool bs_hdmi_audio_describe(const bs_hdmi_audio_reader *r, const char *mpv_out, char *out, size_t size)
{
    size_t len = 0;
    if (size)
        out[0] = '\0';
    char elds[512];
    if (!r->elds || !r->elds(r->ctx, elds, sizeof elds))
        snprintf(elds, sizeof elds, "none read");
    add(out, size, &len, "ELD %s; ", elds);

    /* The running PCM: an HDMI one first (by its id), else any running,
     * else one open but not running. */
    int cards[MAX_PCMS], devices[MAX_PCMS];
    size_t count = r->pcms ? r->pcms(r->ctx, cards, devices, MAX_PCMS) : 0;
    int pick = -1, rank = 0;
    char pick_state[32] = "", pick_id[64] = "";
    for (size_t i = 0; i < count; i++) {
        char text[1024], state[32], id[64] = "";
        if (!r->pcm_file(r->ctx, cards[i], devices[i], "sub0/status", text, sizeof text) ||
            !bs_hdmi_pcm_state(text, state, sizeof state))
            continue;
        if (r->pcm_file(r->ctx, cards[i], devices[i], "info", text, sizeof text))
            field(text, "id", id, sizeof id);
        bool running = strcmp(state, "RUNNING") == 0;
        int this_rank = running ? (strstr(id, "HDMI") ? 3 : 2) : 1;
        if (this_rank > rank) {
            rank = this_rank;
            pick = (int)i;
            snprintf(pick_state, sizeof pick_state, "%s", state);
            snprintf(pick_id, sizeof pick_id, "%s", id);
        }
    }
    if (pick < 0) {
        add(out, size, &len, "pcm: none open");
    } else {
        add(out, size, &len, "pcm card%d dev%d", cards[pick], devices[pick]);
        if (pick_id[0])
            add(out, size, &len, " (%s)", pick_id);
        add(out, size, &len, " %s", pick_state);
        char text[1024];
        bs_hdmi_pcm_params params = {0};
        if (r->pcm_file(r->ctx, cards[pick], devices[pick], "sub0/hw_params", text, sizeof text) &&
            bs_hdmi_pcm_params_parse(text, &params))
            add(out, size, &len, " %u ch %s %u Hz", params.channels, params.format, params.rate);
        else
            add(out, size, &len, ", params unreadable");
        add_map(r, cards[pick], devices[pick], params.channels, out, size, &len);
    }
    if (mpv_out)
        add(out, size, &len, "; mpv out %s", mpv_out);
    else
        add(out, size, &len, "; mpv out: closed");
    return rank >= 2;
}

void bs_hdmi_audio_arm(bs_hdmi_audio_watch *w, int64_t now_ns)
{
    w->due_ns = now_ns + BS_HDMI_PROBE_DELAY_NS;
    if (w->due_ns == 0)
        w->due_ns = 1;
    w->tries = 0;
}

void bs_hdmi_audio_cancel(bs_hdmi_audio_watch *w)
{
    w->due_ns = 0;
    w->tries = 0;
}

bool bs_hdmi_audio_poll(bs_hdmi_audio_watch *w, const bs_hdmi_audio_reader *r, int64_t now_ns, const char *mpv_out,
                        int since_boot, char *out, size_t size)
{
    if (size)
        out[0] = '\0';
    if (!w->due_ns || now_ns < w->due_ns)
        return false;
    if (!r) {
        bs_hdmi_audio_cancel(w);
        return false;
    }
    char line[sizeof w->last];
    bool running = bs_hdmi_audio_describe(r, mpv_out, line, sizeof line);
    if (!running && ++w->tries < BS_HDMI_PROBE_TRIES) {
        w->due_ns = now_ns + BS_HDMI_PROBE_DELAY_NS; /* PipeWire may not have the PCM open yet */
        return false;
    }
    bs_hdmi_audio_cancel(w);
    if (w->last[0] && strcmp(line, w->last) == 0)
        return false; /* the same as last time; the count is not compared */
    snprintf(w->last, sizeof w->last, "%s", line);
    if (since_boot > 0)
        snprintf(out, size, "%s; switch %d since boot", line, since_boot);
    else if (since_boot == 0)
        snprintf(out, size, "%s; no switch since boot", line);
    else
        snprintf(out, size, "%s", line);
    return true;
}
