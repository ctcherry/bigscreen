/*
 * A scripted fake libmpv for the Player adapter's tests (test_player_mpv.c,
 * D-loop step 8). It defines the mpv_* functions mpv_lazy.c forwards, and
 * the four SDL functions player_mpv.c calls (the clock and the window's
 * properties), so src/ui/player_mpv.c runs unchanged against it with no
 * libmpv, no SDL library and no window.
 *
 * The test pushes events onto the newest handle's queue (what mpv's core
 * would send), drains the adapter, and reads back what the adapter sent:
 * every asynchronous command, set and get, in order, and every
 * synchronous call. fake_mpv_core_hung(true) stands for a core thread
 * that answers nothing: a synchronous call made after it (mpv_get_property,
 * mpv_get_property_string, mpv_set_option_string, mpv_terminate_destroy)
 * is counted in fake_mpv.sync_calls_while_hung (and still returns, so the
 * test goes on). A fresh mpv_create clears the hang: that handle's core is
 * new.
 *
 * The clock (bs_mono_ns, osfile/mono.h) moves only when the test advances it, or when
 * the adapter waits on an empty queue with a timeout (the wait at quit).
 */
#ifndef BS_TESTS_UI_FAKE_MPV_H
#define BS_TESTS_UI_FAKE_MPV_H

#include <mpv/client.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FAKE_MPV_SENT 256
#define FAKE_MPV_TEXT 160
#define FAKE_MPV_READS 64
#define FAKE_MPV_OPTIONS 64
#define FAKE_MPV_START_NS 1000000000000LL /* the clock at reset: 1000 s */

typedef enum fake_mpv_sent_kind {
    FAKE_MPV_COMMAND,  /* mpv_command_async: text = the args joined by spaces */
    FAKE_MPV_SET,      /* mpv_set_property_async: name, text = the value (strings and doubles) */
    FAKE_MPV_GET,      /* mpv_get_property_async: name */
} fake_mpv_sent_kind;

typedef struct fake_mpv_sent {
    fake_mpv_sent_kind kind;
    int handle; /* which mpv_create, from 1 */
    uint64_t reply;
    char name[64];
    char text[FAKE_MPV_TEXT];
} fake_mpv_sent;

typedef struct fake_mpv_state {
    int creates;         /* mpv_create calls */
    int preloads;        /* bs_mpv_lazy_preload calls (mpv_lazy.h) */
    int destroys;        /* mpv_terminate_destroy calls */
    int render_frees;    /* mpv_render_context_free calls */
    bool hung;
    size_t sync_calls_while_hung;
    size_t sync_calls;   /* every synchronous call, hung or not */
    /* The synchronous property reads (mpv_get_property, _string), in order. */
    char reads[FAKE_MPV_READS][64];
    size_t read_count;
    /* The options set before mpv_initialize (mpv_set_option_string), in order. */
    struct {
        char name[64];
        char value[FAKE_MPV_TEXT];
    } options[FAKE_MPV_OPTIONS];
    size_t option_count;
    fake_mpv_sent sent[FAKE_MPV_SENT];
    size_t sent_count;
    int64_t now_ns;
    bool desktop_hdr;    /* SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN */
} fake_mpv_state;

extern fake_mpv_state fake_mpv;

/* Frees every handle and clears everything, the clock included. */
void fake_mpv_reset(void);
void fake_mpv_core_hung(bool hung);
void fake_mpv_advance_ms(int64_t ms);

/* What a synchronous read answers on every handle; NULL value: unavailable.
 * Numbers are parsed from the string for INT64 and DOUBLE. chapter-list and
 * track-list answer an empty array unless set to NULL. */
void fake_mpv_set_property(const char *name, const char *value);

/* Events, onto the newest handle's queue. */
void fake_mpv_push_start_file(int64_t entry);
void fake_mpv_push_end_file(int64_t entry, mpv_end_file_reason reason, int error);
/* A command's reply; entry > 0 gives it loadfile's result map. */
void fake_mpv_push_command_reply(uint64_t reply, int error, int64_t entry);
void fake_mpv_push_playback_restart(void);
/* mpv's answer to an mpv_set_property_async with this reply id. */
void fake_mpv_push_set_reply(uint64_t reply, int error);
void fake_mpv_push_shutdown(void);
void fake_mpv_push_log(const char *prefix, mpv_log_level level, const char *text);
/* An observed property's change, by name (the reply id the adapter observed it with). */
void fake_mpv_push_double(const char *name, double value);
void fake_mpv_push_flag(const char *name, bool value);
void fake_mpv_push_string(const char *name, const char *value);
void fake_mpv_push_unset(const char *name); /* MPV_FORMAT_NONE */
/* audio-out-params as mpv sends it: a map. */
void fake_mpv_push_audio_out(int64_t samplerate, const char *channels, int64_t channel_count, const char *format);
/* An asynchronous get's reply: a string value, or error < 0 with no value. */
void fake_mpv_push_get_reply(uint64_t reply, const char *name, int error, const char *value);
/* An asynchronous get's reply as a number: MPV_FORMAT_INT64 or MPV_FORMAT_DOUBLE. */
void fake_mpv_push_get_number_reply(uint64_t reply, const char *name, mpv_format format, double value);
/* demuxer-cache-state's reply (a node map with fw-bytes and total-bytes). */
void fake_mpv_push_cache_state_reply(uint64_t reply, int64_t fw_bytes, int64_t total_bytes);
size_t fake_mpv_queued(void); /* events not yet read from the newest handle */

/* The newest sent record whose kind and name (or the command's first word)
 * match; NULL if none. Counted from `from` (an index into sent). */
const fake_mpv_sent *fake_mpv_find(fake_mpv_sent_kind kind, const char *name, size_t from);
size_t fake_mpv_count(fake_mpv_sent_kind kind, const char *name, size_t from);
/* The value the latest mpv_set_option_string of `name` gave (the one mpv
 * keeps); NULL if it was never set. */
const char *fake_mpv_option(const char *name);
/* How many synchronous reads of `name` were made. */
size_t fake_mpv_reads_of(const char *name);

#endif
