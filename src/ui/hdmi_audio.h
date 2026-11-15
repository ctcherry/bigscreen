/*
 * The HDMI audio line for the playback log (ticket 261): what the sink's
 * ELD says, the ALSA playback PCM that is running (its format, channels,
 * rate and channel map), the layout mpv sends, and the refresh-rate
 * switches since boot (platform/refresh_count.h):
 *
 *   HDMI audio: ELD card0 eld#2.1: KYREL-AVR, speakers [0x4f] ..., LPCM up
 *   to 8 ch; pcm card0 dev3 (HDMI 0) RUNNING 8 ch S32_LE 48000 Hz, map FL
 *   FR FC LFE RL RR SL SR; mpv out 7.1(rear) (8 ch); switch 53 since boot
 *
 * linuxbox's surround came out in the wrong channel order once, after
 * many switches, so the line shows at which switch something changed. It
 * is taken a little after audio starts (PipeWire opens the ALSA PCM only
 * once the sound flows) and logged the first time, then only when it
 * differs from the last one taken. The switch count is context, not
 * compared: nearly every Play switches.
 *
 * This file is pure: the readings come through a bs_hdmi_audio_reader
 * (Linux: /proc/asound and the control device, hdmi_audio_linux.c;
 * Windows: none, hdmi_audio_win32.c), so tests give fakes.
 */
#ifndef BS_HDMI_AUDIO_H
#define BS_HDMI_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Values read from a channel map control at most. */
#define BS_HDMI_MAP_MAX 32
/* The probe's wait after audio starts, and between tries while no PCM is
 * running; how many tries before the line is taken as it is. */
#define BS_HDMI_PROBE_DELAY_NS 2000000000LL
#define BS_HDMI_PROBE_TRIES 3

typedef struct bs_hdmi_audio_reader {
    void *ctx;
    /* Every valid ELD, as bs_hdmi_eld_describe; false: none. */
    bool (*elds)(void *ctx, char *out, size_t size);
    /* The playback PCMs (card, device), in card then device order, up to
     * `max`: how many. */
    size_t (*pcms)(void *ctx, int *cards, int *devices, size_t max);
    /* The text of the PCM's /proc/asound/card<card>/pcm<device>p/<name>
     * ("info", "sub0/status", "sub0/hw_params"); false when unreadable. */
    bool (*pcm_file)(void *ctx, int card, int device, const char *name, char *buf, size_t size);
    /* The PCM's 'Playback Channel Map' control: how many values, or a
     * negative errno. */
    int (*chmap)(void *ctx, int card, int device, long *map, size_t max);
} bs_hdmi_audio_reader;

/* This OS's reader, or NULL where there is none (Windows): no line. */
const bs_hdmi_audio_reader *bs_hdmi_audio_os_reader(void);

/* An SNDRV_CHMAP_* position's name ("FL", "LFE"), or NULL past the
 * table. The flag bits above the position are not part of it. */
const char *bs_hdmi_chmap_name(long position);

/* A sub0/status text's state ("RUNNING", "PREPARED"); false (and "") when
 * the PCM is closed or the text has none. */
bool bs_hdmi_pcm_state(const char *status, char *state, size_t size);

typedef struct bs_hdmi_pcm_params {
    char format[24]; /* "S32_LE" */
    unsigned channels;
    unsigned rate;
} bs_hdmi_pcm_params;

/* A sub0/hw_params text's format, channels and rate; false when the PCM
 * is closed or any of them is missing. */
bool bs_hdmi_pcm_params_parse(const char *hw_params, bs_hdmi_pcm_params *out);

/* The line without "HDMI audio: " and without the switch count, from the
 * reader. `mpv_out` is mpv's layout ("7.1(rear) (8 ch)"), NULL if its
 * audio output isn't open. Returns whether a PCM was running. */
bool bs_hdmi_audio_describe(const bs_hdmi_audio_reader *r, const char *mpv_out, char *out, size_t size);

/* When to take the line and whether to log it. */
typedef struct bs_hdmi_audio_watch {
    char last[1024]; /* the last line taken, without the count; "" = none yet */
    int64_t due_ns;  /* when to take it; 0 = not armed */
    int tries;       /* taken while no PCM was running, this arming */
} bs_hdmi_audio_watch;

/* Audio starts (a Play): take the line BS_HDMI_PROBE_DELAY_NS from now. */
void bs_hdmi_audio_arm(bs_hdmi_audio_watch *w, int64_t now_ns);
/* Paused, stopped or replaced before it was taken: not taken. */
void bs_hdmi_audio_cancel(bs_hdmi_audio_watch *w);

/* From a periodic path: when armed and due, takes the line from `r`. With
 * no PCM running it tries again later, up to BS_HDMI_PROBE_TRIES. Returns
 * true with the whole line in `out` (count appended: `since_boot` < 0 is
 * off, as bs_refresh_count_since_boot) when it is the first one taken or
 * differs from the last, the count aside. */
bool bs_hdmi_audio_poll(bs_hdmi_audio_watch *w, const bs_hdmi_audio_reader *r, int64_t now_ns, const char *mpv_out,
                        int since_boot, char *out, size_t size);

#endif
