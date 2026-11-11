/*
 * Which art the painters prefetch (ticket 31), with no GL, so tests/ui/
 * can check it. A painter's slots are its grid's rows, or a Home row's
 * cards; "forward" is down or right.
 *
 *   - The direction comes from the scroll target's moves: forward until a
 *     move goes back. A reversal, or a move further than a screen (a
 *     letter-strip jump, Home/End), starts afresh.
 *   - The window reaches about a screen ahead in that direction (the other
 *     way at an end) and a slot behind; during a run of quick moves the
 *     same way (a held, repeating key) further ahead, until the run has
 *     been still a while.
 *   - Slots come nearest first, ahead before behind, so the loads (and
 *     uploads) go in that order. The slots in view are asked for first,
 *     from the leading edge: those stay on screen longest, which matters
 *     when uploads can't keep up with a held key.
 *   - textures.c starts prefetches only with spare capacity (no art on
 *     screen waiting), and never at the cost of art wanted lately.
 *   - Decoded art that was only prefetched and has left the window is
 *     dropped before its upload, a couple of frames after (art that was
 *     on screen keeps the 30-frame rule).
 */
#ifndef BS_UI_PREFETCH_RULES_H
#define BS_UI_PREFETCH_RULES_H

#include <stdbool.h>
#include <stdint.h>

#define BS_PREFETCH_RUN_GAP_MS 300.0    /* moves this close make a run (the key repeat: 125, then 62 ms) */
#define BS_PREFETCH_RUN_MOVES 3         /* moves in a run before the window reaches further */
#define BS_PREFETCH_RUN_LINGER_MS 1000.0 /* the further reach lasts this long after the run's last move */
#define BS_PREFETCH_KEEP_FRAMES 2       /* prefetched decoded art out of the window this long is dropped */

/* How far a painter's window reaches. */
typedef struct bs_prefetch_reach {
    float screens;     /* ahead, in screens (the slots in view) */
    float run_screens; /* ahead during a run */
    int min_ahead;     /* slots ahead, at least */
    int behind;        /* slots behind */
} bs_prefetch_reach;

/* Zeroed: no target yet, forward. */
typedef struct bs_prefetch_track {
    bool have;
    float target;    /* the last scroll target, in slots */
    int dir;         /* +1 forward, -1 back; 0 (none yet) counts as forward */
    int run;         /* moves this way in a row, each within BS_PREFETCH_RUN_GAP_MS of the last */
    double last_ms;  /* the last move */
    unsigned resets; /* reversals and jumps so far */
} bs_prefetch_track;

/* The scroll target is now `target` slots; a move of more than `jump`
 * slots is a jump. */
void bs_prefetch_note(bs_prefetch_track *t, float target, float jump, double now_ms);

/* +1 or -1. */
int bs_prefetch_dir(const bs_prefetch_track *t);

/* In a run of quick moves (or lingering after one). */
bool bs_prefetch_running(const bs_prefetch_track *t, double now_ms);

/* Slots ahead, with `visible` slots in view. */
int bs_prefetch_ahead(const bs_prefetch_track *t, const bs_prefetch_reach *r, int visible, double now_ms);

/* The slots to prefetch with [first, last] in view, of `count`, nearest
 * first: ahead, then behind. Writes at most `max`; returns how many. */
int bs_prefetch_slots(const bs_prefetch_track *t, const bs_prefetch_reach *r, int first, int last, int count,
                      double now_ms, int *out, int max);

/* The i-th slot in view (0 <= i <= last - first) to ask for, from the
 * leading edge the way it moves. */
int bs_prefetch_in_view(const bs_prefetch_track *t, int first, int last, int i);

/* ---- Tiers (BIGSCREEN_EXP_PREFETCH_TIERS) ----
 * Art in view, then "near" art (about to scroll in: the first slot
 * ahead, the way it moves), then the deeper prefetch. Near art loads and
 * uploads ahead of deep art, and deep art never holds a loader that
 * visible or near art could use. */
typedef enum bs_prefetch_tier { BS_TIER_VISIBLE, BS_TIER_NEAR, BS_TIER_DEEP } bs_prefetch_tier;

#define BS_PREFETCH_NEAR_SLOTS 1 /* slots ahead of the view that count as near */

/* Of bs_prefetch_slots' slots (the same track, view and count), how many
 * lead it as near: the first BS_PREFETCH_NEAR_SLOTS ahead, the way it
 * moves (the other way at an end), as far as there are slots. */
int bs_prefetch_near(const bs_prefetch_track *t, int first, int last, int count);

/* Whether a deep prefetch may start on a loader now: `deep_busy` loaders
 * already decode deep prefetches, of `loaders`. One loader is always kept
 * for visible and near art (any, with a single loader, when idle). */
bool bs_prefetch_deep_may_start(int deep_busy, int loaders);

/* Jobs to take back from the loaders' queue: queued deep prefetches not
 * started yet, at most `deep_queued`, so the `wanted` visible and near
 * loads not queued yet find room among `max` queued (`queued` now). */
int bs_prefetch_preempt(int queued, int max, int wanted, int deep_queued);

/* Decoded art waiting for its upload, last asked for in frame
 * `last_wanted`: drop it now if it was only prefetched (`shown` false: not
 * drawn since its load started) and has been out of the window for more
 * than BS_PREFETCH_KEEP_FRAMES frames. */
bool bs_prefetch_drop_decoded(uint64_t frame, uint64_t last_wanted, bool shown);

/* ---- The default (ticket 31, decided 2026-11-11) ----
 * Direction-aware prefetch is on for a framebuffer of up to about 1080p
 * (1.25 times its pixels), a fixed margin above; BIGSCREEN_EXP_PREFETCH
 * =1 or 0 overrides. Pool rotation is on at every size
 * (BIGSCREEN_EXP_POOL_ROTATE=0 turns it off); tiers are off. */
#define BS_PREFETCH_AUTO_MAX_PIXELS (1920L * 1080L * 5 / 4)

/* Direction-aware prefetch for a fb_w x fb_h framebuffer: `env` is the
 * override (1 on, 0 off, -1 unset). */
bool bs_prefetch_directed(int env, int fb_w, int fb_h);

#endif
