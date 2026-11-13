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
 * START_FILE nor END_FILE). A path means a file is ending. A core thread
 * blocked in the teardown never answers; one that only waits for a hung
 * demuxer usually does (ADR 0005's amendment, from mpv 0.42.0's source),
 * so an answer is a sign of life, not of an end. (idle-active can't tell:
 * it is true as soon as the stop is handled, before the file has ended.)
 *
 * A stop that hasn't ended is described by what came back from mpv's core
 * since the stop. It showed life when the latest probe answered "a file",
 * or when an event was read after the queue had been found empty since
 * the stop (so it was made after the stop, not left over from playback).
 * At the abandon, a core whose last sign of life is under
 * BS_MPV_STOP_SILENT_NS old is still answering (a slow teardown); one
 * silent for longer went silent partway through its teardown (blocked: the
 * render API deadlock of player_mpv.c's start_mpv was one); and one with
 * no life at all since the stop fits a read blocked on the Media Share.
 * Each abandon records which.
 *
 * At quit (bs_mpv_stop_wait) the queue is read until END_FILE, the probe's
 * "no file", or BS_MPV_STOP_STUCK_NS of observed time, whatever the core
 * is doing: from the stop to the loop's last look at the queue
 * (bs_mpv_stop_looked), plus the wait itself. Time nobody read the queue
 * doesn't count: on Windows the closing stop is followed by a synchronous
 * display mode change on the same thread (winbox: about a second),
 * then the teardown, before detach reads anything. Past the limit, what is
 * already queued is still read; only an empty queue (or a flood of
 * BS_MPV_STOP_LATE_EVENTS) counts as stuck. The check at a new load uses
 * the same limit, counted from the stop.
 *
 * Every abandon is recorded (why, how long after its stop, how long it was
 * listened to, how many events were read) and the summary is logged once,
 * at the first detach. Detach is idempotent: the loop's end and the
 * Player's destroy both call it.
 *
 * What the wait at quit read is tallied, so an abandon at quit says what
 * mpv was doing: each event's name with its count (a fixed number of
 * names; the rest counted as "more"), when the last one came after the
 * stop, and the last mpv log line read, cut short.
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
#define BS_MPV_STOP_SILENT_NS 1000000000LL /* no sign of life this long at an abandon: the core went silent */
#define BS_MPV_STOP_POLL_S 0.1            /* the wait's step before the limit */
#define BS_MPV_STOP_LATE_EVENTS 1000      /* past the limit: at most this many more events read */
#define BS_MPV_STOP_RECORDS 4             /* abandons described in the summary; more are counted */
#define BS_MPV_STOP_KINDS 6               /* event names tallied at quit; more are counted */
#define BS_MPV_STOP_NAME 40               /* an event's name, e.g. "property-change(core-idle)" */
#define BS_MPV_STOP_LOG_TEXT 81           /* the last mpv log line read at quit: 80 chars */
#define BS_MPV_STOP_TRACE_NS 1000000000LL /* at quit, events read this long after the stop are logged */

/* What the wait read from mpv's queue. */
typedef enum bs_mpv_stop_event {
    BS_MPV_STOP_EV_NONE,     /* nothing queued within the timeout */
    BS_MPV_STOP_EV_END_FILE, /* a file ended (its stop only: *load_id) */
    BS_MPV_STOP_EV_NO_FILE,  /* a probe's "no file" that left no stop out */
    BS_MPV_STOP_EV_OTHER,    /* anything else (log lines, property changes, the probe's "a file") */
} bs_mpv_stop_event;

/* mpv's queue (mpv_wait_event) and the clock, for bs_mpv_stop_wait.
 * `next` sets *name to the event's name (mpv_event_name(), or e.g.
 * "property-change(core-idle)"), valid until the next call; NULL when
 * nothing came. */
typedef struct bs_mpv_stop_queue {
    void *self;
    /* *load_id: for an END_FILE, the load it ended (0: not one of ours). */
    bs_mpv_stop_event (*next)(void *self, double timeout_s, const char **name, uint64_t *load_id);
    int64_t (*now_ns)(void *self);
} bs_mpv_stop_queue;

/* What the wait at quit read. Fixed size: no allocation. */
typedef struct bs_mpv_stop_tally {
    struct {
        char name[BS_MPV_STOP_NAME];
        size_t count;
    } kinds[BS_MPV_STOP_KINDS];
    size_t used;    /* kinds in use */
    size_t more;    /* events whose name found no free kind */
    size_t events;  /* all of them */
    int64_t last_ns; /* when the last one was read */
    char last_log[BS_MPV_STOP_LOG_TEXT]; /* "[prefix] text" of the last log line, cut short ("": none) */
} bs_mpv_stop_tally;

/* One abandoned handle. */
typedef struct bs_mpv_stop_record {
    const char *why;      /* a static string: "at a new load", "at quit" */
    int64_t at_ns;        /* when */
    int64_t stop_age_ns;  /* how long after its stop */
    int64_t listened_ns;  /* how long bs_mpv_stop_wait read the queue (0: not at quit) */
    size_t events;        /* events read meanwhile */
    bool answering;       /* mpv's core showed life since the stop, else none (unresponsive) */
    int64_t life_age_ns;  /* when answering: its last sign of life, after the stop */
    bool silent;          /* when answering: that was over BS_MPV_STOP_SILENT_NS before the abandon */
    bs_mpv_stop_tally read; /* at quit: what was read */
} bs_mpv_stop_record;

#define BS_MPV_STOP_PENDING 8             /* unanswered stops kept apart on one handle */

/* One stop whose file hasn't ended. */
typedef struct bs_mpv_stop_pending {
    uint64_t load_id; /* the load it stopped (bs_player_load.id); 0 = no file known */
    uint64_t probe;   /* the latest file probe sent after it */
    int64_t sent_ns;  /* when it was first sent */
} bs_mpv_stop_pending;

typedef struct bs_mpv_stop {
    bs_mpv_stop_pending pending[BS_MPV_STOP_PENDING]; /* oldest first */
    size_t pending_count;
    bool stopping;    /* pending_count > 0: a stop was sent, its end-file (or a probe's "no file") not seen yet */
    int64_t stop_ns;  /* when the oldest unanswered stop was sent */
    int64_t looked_ns; /* when the loop last read the queue to the end */
    uint64_t probe;   /* the latest file probe's number (0: none yet) */
    bool answering;   /* mpv's core showed life since the stop */
    int64_t life_ns;  /* when it last did */
    bool detached;    /* detach ran since the last attach */
    size_t abandoned; /* handles left behind */
    size_t reported;  /* of those, already in a summary */
    bs_mpv_stop_tally quit; /* what the latest wait at quit read */
    bs_mpv_stop_record records[BS_MPV_STOP_RECORDS];
} bs_mpv_stop;

/* What a wait found. */
typedef struct bs_mpv_stop_wait_result {
    bool stuck;
    bool answering; /* mpv's core showed life since the stop */
    int64_t listened_ns;
    size_t events;
} bs_mpv_stop_wait_result;

/* A stop is sent at now_ns for load_id (bs_mpv_files_stopped: 0 = no file
 * known): returns the file probe's number (never 0) to send after it. Each
 * load's stop is kept apart, so one file's end ends only its own stop; the
 * same load stopped again keeps its entry and its time, with the new
 * probe. Past BS_MPV_STOP_PENDING unanswered stops the newest slot is
 * reused. The limit counts from the oldest unanswered stop. */
uint64_t bs_mpv_stop_sent(bs_mpv_stop *s, uint64_t load_id, int64_t now_ns);
/* The loop read mpv's queue to the end at now_ns (the drain). */
void bs_mpv_stop_looked(bs_mpv_stop *s, int64_t now_ns);
/* An event other than END_FILE (or a probe's answer) was read at now_ns:
 * it shows the core is alive if the queue had been found empty since the
 * stop (else it may be left over from before the stop). */
void bs_mpv_stop_heard(bs_mpv_stop *s, int64_t now_ns);
/* An END_FILE for load_id was read (bs_mpv_files_end's *ended): that
 * load's stop has ended; another load's stop may still be out. 0, or a
 * load with no stop out, ends nothing. */
void bs_mpv_stop_end_file(bs_mpv_stop *s, uint64_t load_id);
/* Every stop is over without its END_FILE: mpv's core quit by itself
 * (MPV_EVENT_SHUTDOWN), its files closed. */
void bs_mpv_stop_cleared(bs_mpv_stop *s);
/* A file probe's answer, read at now_ns. "No file" ends every stop whose
 * latest probe is at most `probe`: mpv handles requests in order, so when
 * it reached that probe with no file, every file stopped before it had
 * ended or never started. True when no stop is left. Only the latest
 * probe's "a file" shows the core alive; an older one's changes nothing. */
bool bs_mpv_stop_probe_answer(bs_mpv_stop *s, uint64_t probe, bool no_file, int64_t now_ns);
/* An mpv log line was read during the wait at quit: kept, cut to 80
 * chars, as "[prefix] text" (trailing newlines dropped). */
void bs_mpv_stop_quit_log(bs_mpv_stop *s, const char *prefix, const char *text);
/* The tally as text: "log-message x3, property-change(core-idle) x2, the
 * last 2.7 s after the stop, the last log line "[cplayer] ..."" (stop_ns:
 * when the stop was sent). Empty when nothing was read. */
void bs_mpv_stop_tally_text(const bs_mpv_stop_tally *t, int64_t stop_ns, char *out, size_t size);
/* The stop is past the limit at now_ns with nothing to show for it: the
 * check at a new load, where the loop has been draining the queue (a
 * silent hung mpv may not wake the loop, so the time since the stop
 * counts, not the time since the last look). */
bool bs_mpv_stop_stuck(const bs_mpv_stop *s, int64_t now_ns);
/* At quit: reads the queue until the stop ends or counts as stuck (see
 * above). Nothing to wait for (not stopping): not stuck, at once. */
bs_mpv_stop_wait_result bs_mpv_stop_wait(bs_mpv_stop *s, const bs_mpv_stop_queue *q);
/* The warning for leaving the handle behind at now_ns (before
 * bs_mpv_stop_abandoned): how long, what was read, and whether the core
 * was still answering, went silent, or never answered. `wait`: NULL at a
 * new load. */
void bs_mpv_stop_abandon_line(const bs_mpv_stop *s, int64_t now_ns, const char *why,
                              const bs_mpv_stop_wait_result *wait, char *out, size_t size);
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
