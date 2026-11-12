/*
 * When a stopped mpv counts as stuck, and what bigscreen says about the
 * ones it leaves behind (player_mpv.c; tickets 21, 66 and the detach fix).
 *
 * On a hung Media Share mpv's `stop` never ends the file (ADR 0005's
 * amendment): END_FILE never comes, and mpv_terminate_destroy would block.
 * Such a handle is abandoned. A healthy stop's END_FILE normally comes in
 * about 0.1 s, so a stop counts as stuck once BS_MPV_STOP_STUCK_NS have
 * passed without it.
 *
 * The file probe also ends a stop: each stop asks mpv for `path` after it
 * (an asynchronous get, answered in order on mpv's core thread). "No such
 * property" means mpv had no file to stop: a stop before a just-sent
 * loadfile started, or after the file ended. Then no END_FILE ever comes
 * (checked with libmpv 2.5: loadfile then stop at once gives neither
 * START_FILE nor END_FILE). A path means a file is ending, and a hung core
 * thread never answers. (idle-active can't tell: it is true as soon as the
 * stop is handled, before the file has ended.)
 *
 * At quit (bs_mpv_stop_wait) the queue is read until END_FILE, the probe's
 * "no file", or the limit. There the stop gets BS_MPV_STOP_STUCK_NS of
 * observed time: from the stop to the loop's last look at the queue
 * (bs_mpv_stop_looked), plus the wait itself. Time nobody read the queue
 * doesn't count: on Windows the closing stop is followed by a synchronous
 * display mode change on the same thread (winbox: about a second),
 * then the teardown, before detach reads anything. Past the limit, what is
 * already queued is still read; only an empty queue (or a flood of
 * BS_MPV_STOP_LATE_EVENTS) counts as stuck.
 *
 * Every abandon is recorded (why, how long after its stop, how long it was
 * listened to, how many events were read) and the summary is logged once,
 * at the first detach. Detach is idempotent: the loop's end and the
 * Player's destroy both call it.
 *
 * Pure (the caller passes the time, and the queue behind an interface), so
 * tests/ui/ can drive it with a scripted queue.
 */
#ifndef BS_UI_MPV_STOP_H
#define BS_UI_MPV_STOP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BS_MPV_STOP_STUCK_NS 2000000000LL /* a stop's end-file normally comes in ~0.1 s */
#define BS_MPV_STOP_POLL_S 0.1            /* the wait's step before the limit */
#define BS_MPV_STOP_LATE_EVENTS 1000      /* past the limit: at most this many more events read */
#define BS_MPV_STOP_RECORDS 4             /* abandons described in the summary; more are counted */

/* What the wait read from mpv's queue. */
typedef enum bs_mpv_stop_event {
    BS_MPV_STOP_EV_NONE,     /* nothing queued within the timeout */
    BS_MPV_STOP_EV_END_FILE, /* a file ended */
    BS_MPV_STOP_EV_NO_FILE,  /* the latest file probe's answer: no file */
    BS_MPV_STOP_EV_OTHER,    /* anything else (log lines, property changes, the probe's "a file") */
} bs_mpv_stop_event;

/* mpv's queue (mpv_wait_event) and the clock, for bs_mpv_stop_wait. */
typedef struct bs_mpv_stop_queue {
    void *self;
    bs_mpv_stop_event (*next)(void *self, double timeout_s);
    int64_t (*now_ns)(void *self);
} bs_mpv_stop_queue;

/* One abandoned handle. */
typedef struct bs_mpv_stop_record {
    const char *why;      /* a static string: "at a new load", "at quit" */
    int64_t at_ns;        /* when */
    int64_t stop_age_ns;  /* how long after its stop */
    int64_t listened_ns;  /* how long bs_mpv_stop_wait read the queue (0: not at quit) */
    size_t events;        /* events read meanwhile */
} bs_mpv_stop_record;

typedef struct bs_mpv_stop {
    bool stopping;    /* a stop was sent, its end-file (or the probe's "no file") not seen yet */
    int64_t stop_ns;  /* when the first unanswered stop was sent */
    int64_t looked_ns; /* when the loop last read the queue to the end */
    uint64_t probe;   /* the latest file probe's number (0: none yet) */
    bool detached;    /* detach ran since the last attach */
    size_t abandoned; /* handles left behind */
    size_t reported;  /* of those, already in a summary */
    bs_mpv_stop_record records[BS_MPV_STOP_RECORDS];
} bs_mpv_stop;

/* What a wait found. */
typedef struct bs_mpv_stop_wait_result {
    bool stuck;
    int64_t listened_ns;
    size_t events;
} bs_mpv_stop_wait_result;

/* A stop is sent at now_ns: returns the file probe's number (never 0) to
 * send after it. The limit counts from the first unanswered stop. */
uint64_t bs_mpv_stop_sent(bs_mpv_stop *s, int64_t now_ns);
/* The loop read mpv's queue to the end at now_ns (the drain). */
void bs_mpv_stop_looked(bs_mpv_stop *s, int64_t now_ns);
/* An END_FILE was read: whatever was stopping has ended. */
void bs_mpv_stop_end_file(bs_mpv_stop *s);
/* A file probe's answer. True when it ends the stop: it is the latest
 * probe and mpv had no file. An older probe's answer is stale (a load and
 * another stop came after it) and changes nothing. */
bool bs_mpv_stop_probe_answer(bs_mpv_stop *s, uint64_t probe, bool no_file);
/* The stop is past the limit at now_ns with nothing to show for it: the
 * check at a new load, where the loop has been draining the queue (a
 * silent hung mpv may not wake the loop, so the time since the stop
 * counts, not the time since the last look). */
bool bs_mpv_stop_stuck(const bs_mpv_stop *s, int64_t now_ns);
/* At quit: reads the queue until the stop ends or counts as stuck (see
 * above). Nothing to wait for (not stopping): not stuck, at once. */
bs_mpv_stop_wait_result bs_mpv_stop_wait(bs_mpv_stop *s, const bs_mpv_stop_queue *q);
/* The handle is left behind at now_ns. `why` must be a static string. */
void bs_mpv_stop_abandoned(bs_mpv_stop *s, int64_t now_ns, const char *why, const bs_mpv_stop_wait_result *wait);
/* Detach starts: true the first time after an attach (bs_mpv_stop_attach),
 * false when it already ran (a second detach is a no-op). */
bool bs_mpv_stop_detach(bs_mpv_stop *s);
void bs_mpv_stop_attach(bs_mpv_stop *s);
/* The summary of the abandons not yet reported, as one line, at now_ns.
 * False (nothing to log) when there are none. */
bool bs_mpv_stop_summary(bs_mpv_stop *s, int64_t now_ns, char *out, size_t size);

#endif
