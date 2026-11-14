/*
 * The loop's decision, once a pass (ADR 0004): draw a frame, do a slice of
 * idle prewarm, pump art uploads, or sleep, and until when. loop.c gathers
 * the inputs and carries the answer out; every deadline the loop wakes for
 * is one field here:
 *
 *   - the animations' end (bs_renderer_animations_end);
 *   - the upload pump, every BS_UPLOAD_PUMP_MS while uploads are pending
 *     (bs_loop_after_pump);
 *   - the core's next deadline (bs_core_next_deadline_ms);
 *   - the dev aids' delayed shot and action waits;
 *   - the bench's script;
 *   - while the output is stalled, the BS_PACE_STALLED_POLL_MS poll. Not
 *     removable: it is the only thing that sees the output presenting
 *     again, as the pacer's frame callbacks arrive on its own Wayland
 *     queue, which SDL's wait doesn't return for;
 *   - the devices: the pad poll, the hot-plug recheck, the pointer's hiding
 *     (bs_devices_next_ms);
 *   - the window-mode check (bs_window_mode_next_check).
 *
 * Pure, so tests/ui/ runs it on every OS.
 */
#ifndef BS_UI_LOOP_RULES_H
#define BS_UI_LOOP_RULES_H

#include <stdbool.h>
#include <stdint.h>

#include "ui/pace_rules.h" /* BS_PACE_STALLED_POLL_MS */

#define BS_UPLOAD_PUMP_MS 8.0              /* between pumps */
#define BS_LOOP_RESAMPLE_AFTER_WAIT_MS 1.0 /* a frame-callback wait at least this long: look at input again */
#define BS_LOOP_MPV_PRELOAD_LATEST_MS 5000.0 /* libmpv opened ahead of the first Play by then (ticket 226) */

typedef struct bs_loop_inputs {
    double now_ms;
    bool dirty;               /* a frame was asked for: the revision moved, a window event, a drain, the trailing frame */
    double animations_end_ms; /* bs_renderer_animations_end: > now_ms while animating; -1 = none */
    bool every_vsync;         /* the playback screen shows video and it is playing (ADR 0005) */
    bool hidden;              /* window_hidden() */
    bool display_hidden;      /* bs_display_follow_hidden(&L->follow, L->display_gone) */
    bool stalled;             /* the frame callback went unanswered (ADR 0004) */
    bool prewarm;             /* L->prewarm && L->first_frame_ms > 0 */
    bool uploads_pending;     /* bs_renderer_uploads_pending() */
    /* Deadlines, monotonic ms; -1 = none. */
    double core_ms;           /* bs_core_next_deadline_ms */
    double dev_ms;            /* dev_shot_due_ms */
    double bench_ms;          /* bs_bench_next_deadline_ms; -1 with no bench */
    double devices_ms;        /* bs_devices_next_ms */
    double window_check_ms;   /* bs_window_mode_next_check */
} bs_loop_inputs;

typedef enum bs_loop_step {
    BS_LOOP_DRAW,    /* draw a frame now */
    BS_LOOP_PREWARM, /* a slice of bs_renderer_prewarm, look at events, come back */
    BS_LOOP_PUMP,    /* bs_renderer_pump_uploads, then bs_loop_after_pump */
    BS_LOOP_SLEEP,   /* wait for an event, until wake_ms at the latest */
} bs_loop_step;

typedef struct bs_loop_decision {
    bs_loop_step step;
    double wake_ms; /* PUMP, SLEEP: -1 = only an event wakes; a time in the past = don't block */
} bs_loop_decision;

/* The earlier of two deadlines; -1 = none on either side. */
double bs_loop_earliest(double a, double b);
/* A frame is drawn this pass: (dirty || animating || every_vsync) and not
 * hidden, display_hidden or stalled. Needs no deadline, so the loop can ask
 * before bs_devices_pass, which wants to know. */
bool bs_loop_draws(const bs_loop_inputs *in);
/* DRAW if bs_loop_draws; else PREWARM if in->prewarm; else PUMP if uploads
 * are pending and a frame could follow (not hidden, display_hidden or
 * stalled); else SLEEP. wake_ms is the earliest of core_ms, dev_ms, bench_ms,
 * devices_ms, window_check_ms and, while stalled, now_ms + BS_PACE_STALLED_POLL_MS. */
bs_loop_decision bs_loop_decide(const bs_loop_inputs *in);
/* After a PUMP step: `shown` is what the pump returned (art on screen is
 * ready), `still_pending` is bs_renderer_uploads_pending() after it. DRAW if
 * shown; else SLEEP until before.wake_ms, or now_ms + BS_UPLOAD_PUMP_MS if
 * that is sooner and uploads are still pending. */
bs_loop_decision bs_loop_after_pump(bs_loop_decision before, double now_ms, bool shown, bool still_pending);
/* UL-11: the wait for the frame callback took this long; look at input
 * again before the frame is drawn? */
bool bs_loop_resample_after_wait(double waited_ms);
/* Decision 9 (UL-3): whether the output shows anything, for the core's
 * bs_core_on_presenting / bs_core_on_not_presenting. Not stalled and not
 * hidden. display_hidden is left out on purpose: it is the core's own
 * Display loss coming back through bs_display_follow_hidden, and reporting
 * it would tell the core of its own decision. */
bool bs_loop_presenting(const bs_loop_inputs *in);

/* What the core was last told, and which core (its bs_core_id, never its
 * address, which a new core can reuse: ticket 234): a new one (the first
 * pass, or after Try again or a late Media Share swap) starts out
 * presenting. Zeroed, nothing was told yet. */
typedef struct bs_loop_told {
    uint64_t core_id;
    bool presenting;
} bs_loop_told;

typedef enum bs_loop_tell {
    BS_LOOP_TELL_NOTHING,         /* no change for this core */
    BS_LOOP_TELL_PRESENTING,      /* bs_core_on_presenting */
    BS_LOOP_TELL_NOT_PRESENTING,  /* bs_core_on_not_presenting */
} bs_loop_tell;

/* Once a pass, with bs_loop_presenting's answer: what to tell the core
 * whose bs_core_id is `core_id` (never 0), and `t` updated to it. */
bs_loop_tell bs_loop_presenting_tell(bs_loop_told *t, uint64_t core_id, bool presenting);

/* What the loop does between the frame callback and the frame, the window
 * before the compositor's latch (ticket 168). Only input is read again
 * (`poll`, when the wait was real), so a press that came during the wait
 * is in this frame. The core's due deadline (a held key's repeat, a timer)
 * never runs there (`tick` is always false): its model rebuild and the
 * renderer's new-card work would eat into the time before the latch and
 * make the swap miss it; it runs at the next pass, after the swap, as it
 * did before UL-11. */
typedef struct bs_loop_post_wait {
    bool poll; /* poll_events again */
    bool tick; /* run the core's due tick */
} bs_loop_post_wait;
bs_loop_post_wait bs_loop_after_wait(double waited_ms, bool core_due);
/* Ticket 226: libmpv is opened ahead of the first Play (mpv_lazy.h), on
 * its own thread, so the first Play's start check answer doesn't open it
 * on the loop thread (on Windows a 120 MB DLL that Defender scans). Not
 * before the first frame, so the cold start never shares the disk or a
 * core with it; then once the start-up's work is done (`settled`: the
 * first Home frame with cards, with nothing to draw and no art to
 * upload), or BS_LOOP_MPV_PRELOAD_LATEST_MS after the first frame at the
 * latest. first_frame_ms 0: no frame yet. */
bool bs_loop_mpv_preload_due(double first_frame_ms, bool settled, bool drawing, bool uploads_pending, double now_ms);
/* After that poll: follow the model (after_input, the renderer's update)
 * only when it changed: another core (Try again), or its revision moved.
 * Otherwise the frame draws the model as it was. */
bool bs_loop_update_after_wait(bool polled, bool same_core, uint64_t revision_before, uint64_t revision_after);

#endif
