/* `bigscreen --bench`; see bench.h. Measurement approach from the
 * render-loop spike (prototype/render-loop-spike, wayland-frame-pacing). */
#include "ui/bench.h"

#include <epoxy/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/action.h"
#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/art_io.h"
#include "platform/art_store.h"
#include "platform/artwork.h"
#include "platform/switches.h"
#include "ui/bench_os.h"
#include "ui/bench_player.h"
#include "ui/bench_report.h"
#include "ui/bench_rules.h"
#include "ui/bench_testing.h"
#include "ui/cold_start.h"
#include "ui/gfx.h"
#include "ui/mono.h"
#include "ui/pacer.h"
#include "ui/textures.h"

#define COLD_START_GIVE_UP_MS 30000.0
#define SETTLE_AFTER_HOME_MS 3000.0
#define QUIET_BEFORE_SCRIPT_MS 6500.0 /* the model must have held still this long (the rail collapses ~5 s in) */
#define QUIET_GIVE_UP_AFTER_HOME_MS 25000.0
#define ART_POLL_MS 250.0 /* waiting for the Artwork Pipeline to go quiet (ticket 256) */
#define HIDE_GRACE_MS 600.0 /* the window needs a moment to be hidden / the output to stall */
#define DPMS_AFTER_HOLD_MS 100.0 /* the display hold let go (S_HOLD) to the display turned off (S_DPMS) */
/* The idle phase starts once no frame has been drawn for this long, so the
 * art has finished loading and the last frame's work has settled. */
#define IDLE_SETTLE_MS 3000.0
/* The driver baseline: one plain GL window and context, idle, sampled at
 * create before the renderer, its upload context and the workers exist. */
#define DRIVER_BASELINE_SETTLE_MS 500.0
#define DRIVER_BASELINE_MS 3000.0
#define DRIVER_BASELINE_SHORT_MS 1000.0
#define QRING 4

enum { P_LOAD, P_IDLE, P_HOME_SCROLL, P_HOME_FANART, P_MOVIES_GRID, P_FAST_SCROLL, P_PAGES, P_RETURN, P_STANDBY, P_HIDDEN,
       P_COUNT };

typedef struct phase_def {
    const char *name;
    const char *what;
    bool animating; /* the frame bars apply */
    bool silent;    /* no frames may be drawn (after the grace) */
    bool idle;      /* idle bars */
} phase_def;

static const phase_def defs[P_COUNT] = {
    {"load", "start to Home with cards, then a settle", false, false, false},
    {"idle", "Home, nothing moving", false, false, true},
    {"home-scroll", "Home row: taps, long holds (repeat)", true, false, false},
    {"home-fanart", "Home focus moves: fanart cross-fades", true, false, false},
    {"movies-grid", "Movies grid: long holds, pages, jumps", true, false, false},
    {"fast-scroll", "Movies grid: Down held through it, letter-strip jumps", true, false, false},
    {"pages", "open and close Movie pages and the Menu", true, false, false},
    {"return", "Play and Stop on Movie pages (a stand-in Player): the way back", true, false, false},
    {"standby", "TV off, session unlocked, input still arriving", false, true, false},
    {"hidden", "window minimised, input still arriving", false, true, false},
};

typedef struct dv {
    double *v;
    size_t n, cap;
} dv;

static void dv_push(dv *d, double x)
{
    if (d->n == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 256;
        d->v = bs_xrealloc(d->v, d->cap * sizeof *d->v);
    }
    d->v[d->n++] = x;
}

/* Card art's wait over the cards that came on screen: those whose art
 * was ready count 0 ms (so fewer bare cards can't look like a slower
 * wait); bare ones that left before their art are left out. */
static double wait_all(dv *lat, size_t shown, size_t bare, double p)
{
    return bs_bench_pct_with_zeros(lat->v, lat->n, shown > bare ? shown - bare : 0, p);
}

/* The bench's percentile (bench_rules.h: nearest rank); sorts in place. */
static double pct(dv *d, double p) { return bs_bench_pct(d->v, d->n, p); }

#define MAX_TIDS 512
#define TOP_THREADS 12

/* A thread that woke during an idle phase, for the breakdown. */
typedef struct thread_wakes {
    unsigned long tid;
    long n;
    bs_bench_os_thread who;
} thread_wakes;

typedef struct phase {
    bool ran;
    double t0, t1;
    double cpu0_ms, cpu1_ms;
    double gpu0_ms, gpu1_ms; /* this process's GPU busy (bs_bench_os_gpu_busy_ms), -1 = unknown */
    long sw_all, sw_main; /* context switches during the phase (bench_os.h says which) */
    bs_bench_os_switches snap[MAX_TIDS];
    int snap_n;
    bs_bench_frames fr; /* the swap-to-swap accounting (bench_rules.h) */
    dv cb_int, cpu, gpu, tot, lat;
    dv layer[BS_GFX_LAYER_COUNT]; /* GPU ms per frame by layer (BIGSCREEN_BENCH_LAYERS) */
    dv mhz; /* the GPU's clock per frame, sampled at its swap (ticket 42) */
    long frames, late_frames, cb_slots, wakes;
    long sleeps; /* the loop went to sleep (and so woke again) */
    thread_wakes top[TOP_THREADS]; /* idle phases: the threads that switched most */
    int top_n;
    bool switches_known;  /* the OS gave both snapshots */
    bs_bench_split split; /* idle phases: ours against the driver's/the OS's (bench_rules.h) */
    long fs_frames;      /* of `frames`, drawn while the window was fullscreen (ticket 60) */
    double wake_max_ms;
    double grace_ms; /* frames this far into the phase are not yet counted as "late" */
    /* Art (textures.h's counts): at the start, then the phase's own. */
    bs_textures_counts art0;
    size_t cards_shown, cards_bare, card_frames_bare;
    double upload_max_ms, upload_max_any_ms;
    dv art_lat; /* card art, ms from on screen to ready */
    size_t io0, io1; /* art_io marks (ticket 37): the art loads finished in the phase */
    size_t art_made0, art_made; /* the Artwork Pipeline's images made: at the start, and during the phase (ticket 256) */
    /* Ticket 41: the first frames after the playback screen went. */
    size_t returns, return_frames, return_makes;
    double return_make_max_ms, return_frame_max_ms, return_storage_ms;
    bs_bench_back back; /* ticket 84: those frames' intervals, on their own */
} phase;

/* S_ACT: an Action tapped; S_HELD_*: one held (ticket 85: never keys).
 * S_CHECK: the model as `arg` (a bs_bench_expect) says, or the run stops.
 * S_TO_COLUMN0: Lefts to the grid row's first column. S_RETURN_END: the
 * return phase's steps end (where a skipped return phase resumes).
 * S_HELD_GUARDED: `arg` held, let go early where bs_bench_held_done says
 * (a Left at the row's first card, ticket 160; an Up at the grid's top
 * row, ticket 191); its S_HELD_UP is then a no-op. S_TO_STRIP: closed-loop
 * moves onto the letter strip (bs_bench_to_strip_move, ticket 191).
 * S_TO_SCROLL_ROW: Downs to home-scroll's row (bs_bench_scroll_row), or,
 * with none, the phase's steps are skipped up to S_SCROLL_END (ticket 161). */
typedef enum step_kind {
    S_PHASE,
    S_ACT,
    S_HELD_DOWN,
    S_HELD_UP,
    S_HELD_GUARDED,
    S_CHECK,
    S_TO_COLUMN0,
    S_TO_STRIP,
    S_RETURN_END,
    S_TO_SCROLL_ROW,
    S_SCROLL_END,
    S_MIN,
    S_RESTORE,
    S_HOLD,
    S_DPMS,
    S_ANNOUNCE,
    S_END
} step_kind;
typedef struct step {
    double at;
    step_kind kind;
    const char *name;
    int arg;
} step;

typedef struct qslot {
    GLuint id;
    bool busy;
    int phase;
    double cpu;
    long frame; /* index into the trace, or -1 */
    double mhz; /* the GPU's clock at the frame's swap, -1 unknown (ticket 42) */
} qslot;

/* BIGSCREEN_BENCH_TRACE: one line per frame drawn, for finding what a
 * missed vsync coincided with. */
typedef struct trace_rec {
    int phase;
    double begin, cpu, swap, gpu; /* ms since the bench started; cpu/gpu durations */
    double interval;              /* swap to swap when back to back, else -1 */
    double w0, w1;                /* waiting for the frame callback before it */
    double post;                  /* from that wait's end to the frame's begin, ms (ticket 168) */
    double cb; /* that callback's compositor stamp, ms since the bench started if the compositor
                * stamps with CLOCK_MONOTONIC (KWin does), or -1 */
    float layer[BS_GFX_LAYER_COUNT]; /* with BIGSCREEN_BENCH_LAYERS */
    long draws;                      /* the frame's draw calls */
} trace_rec;

struct bs_bench {
    SDL_Window *win;
    bool owns;
    const char *pacing, *pacing_json; /* bs_pacer_label */
    double hz, period_ms;
    bool short_run;
    int standby_s;
    bool dpms;
    bool display_off; /* S_HOLD: the display may go off (keep_awake.h) */
    double standby_grace_s;
    char *json_path;

    double t_create;
    unsigned long main_tid; /* the loop thread, for the main thread's switches */
    /* The driver baseline (bench_rules.h): measured here, or from
     * BIGSCREEN_BENCH_DRIVER_BASELINE; base_from NULL = unknown. */
    const char *base_from;
    bs_bench_driver drv_base;
    bs_bench_split base_split; /* when measured here */
    double base_pause_ms;      /* the sample's time, taken off the cold start */
    double pause_from, pause_to; /* the sample, on the loop clock (ticket 86) */
    double cold_hidden_ms;     /* the opening beside the window the sample hid, added back (ticket 86) */
    double adapter_join, adapter_done; /* the Display adapter's join and its opener's finish (ticket 86), -1 unknown */
    double cold_ms, cold_abs;
    bool gave_up;
    uint64_t seen_rev;
    double rev_changed_at;
    bool timer_queries;
    bool no_gl; /* bs_bench_fixture: no GL objects were made */
    /* bs_bench_fake_queries (tests): answers the timer queries instead of GL */
    bool (*fake_q)(void *ctx, long frame, double *ms);
    void *fake_ctx;
    bool layers; /* BIGSCREEN_BENCH_LAYERS: per-layer GPU timestamps */
    int ncols;   /* layers reported: the coarse ones, or all with BIGSCREEN_BENCH_LAYERS=2 */
    dv up_t0, up_t1; /* the upload thread's batches (CPU, ms since t_create), for the trace */
    unsigned long long up_k;
    double gpu_max_mhz; /* bs_bench_os_gpu_mhz's top clock, -1 unknown */
    const char *clock_source; /* NULL: bs_bench_os_gpu_clock_source() when the results are filled; the fixed run sets its own */
    bool capacity;      /* BIGSCREEN_BENCH_CAPACITY: the capacity diagnostic (ticket 60) */
    bs_bench_gpu_clocks clocks; /* the clock's limits at create, with it */
    int last_q;         /* the query slot of the frame being swapped, -1 none */
    char *trace_path; /* BIGSCREEN_BENCH_TRACE */
    bool pres_on;     /* presentation feedback (pacer.h) */
    bs_bench_present *pres; /* one per swap, with pres_on */
    size_t pres_n, pres_cap;
    size_t swaps;     /* swaps so far: the index of a frame's trace and presentation records */
    double w0, w1;    /* the last wait for a frame callback */
    trace_rec *trace;
    size_t trace_n, trace_cap;

    step *steps;
    size_t nsteps, cap, next;
    double base;
    int cur;
    int last_phase;     /* the last phase entered, -1 none (for "stopped after ...") */
    bool complete;      /* the script reached S_END (ticket 80) */
    char stop_why[320]; /* why the script stopped itself, "" none */
    char stop_note[480];
    bool refused;        /* the grids weren't A-Z and unfiltered: the script never started (ticket 85) */
    int skip_until;      /* steps are skipped up to this kind (S_RETURN_END, S_SCROLL_END); -1 none */
    int guarded_hold;    /* the Action held by S_HELD_GUARDED, to let go where bs_bench_held_done says; -1 none */
    bool return_skipped; /* Play showed a message: the return phase's steps are skipped, and its bars */
    bool scroll_skipped; /* no Home row long enough: home-scroll is skipped (ticket 161) */
    char scroll_skip_note[64];
    bool writes_known;   /* the Household's state writes were read when the script started */
    uint64_t writes0, writes1; /* bs_core_household_writes then, and at the last poll */
    bs_textures *tex; /* the art cache, for the per-phase art counts; NULL until the renderer exists */
    /* The Artwork Pipeline (ticket 256): the script waits for it to go
     * quiet before idle. NULL: none to ask. */
    bs_artwork *artwork;
    double art_wait_from; /* when the wait began (loop clock); -1 not yet */
    size_t art_wait_made0;
    double art_waited_ms; /* how long it waited */
    size_t art_wait_made; /* images made meanwhile */
    bool art_capped;      /* the cap reached with the pipeline still busy */
    double art_next_poll; /* while waiting: when to ask it again */
    phase ph[P_COUNT];

    qslot q[QRING];
    int qi;
    bool q_active;
    double fr_t0, fr_cpu;
    int fr_phase;
    bool have_prev;
    double last_swap;
    bool slept;
    uint32_t cb_last;
    bool cb_valid;
    uint32_t cb_at_prev, cb_at_begin;
    bool cb_prev_valid, cb_begin_valid;
    bool prev_continuous; /* the last frame followed straight on from the one before */
    int burst;            /* frames in the current run without a sleep, this one included */
    double pending_input;
    size_t back_seen; /* textures.h's return_frames at the last read (ticket 84) */
};

_Static_assert(BS_PRESENT_ZERO_COPY == BS_BENCH_PRESENT_ZERO_COPY && BS_PRESENT_VSYNC == BS_BENCH_PRESENT_VSYNC &&
                   BS_PRESENT_HW_CLOCK == BS_BENCH_PRESENT_HW_CLOCK &&
                   BS_PRESENT_HW_COMPLETION == BS_BENCH_PRESENT_HW_COMPLETION,
               "the presentation flags are the protocol's");

/* ---- Phases ------------------------------------------------------------- */

/* A thread's switches since `snap` (bench_rules.h: one that started in
 * between counts at least 1). */
static long switched(const bs_bench_os_switches *snap, int snap_n, const bs_bench_os_switches *now)
{
    return bs_bench_thread_wakes(snap, snap_n, now);
}

/* An idle phase's busiest threads, named while they still run. */
static void note_thread(phase *p, unsigned long tid, long n, const bs_bench_os_thread *who)
{
    if (n <= 0)
        return;
    int at = p->top_n;
    while (at > 0 && p->top[at - 1].n < n)
        at--;
    if (at >= TOP_THREADS)
        return;
    int last = p->top_n < TOP_THREADS ? p->top_n : TOP_THREADS - 1;
    for (int k = last; k > at; k--)
        p->top[k] = p->top[k - 1];
    p->top[at] = (thread_wakes){.tid = tid, .n = n, .who = *who};
    if (p->top_n < TOP_THREADS)
        p->top_n++;
}

/* One thread's wakeups into a window's split: ours, the driver's/the OS's,
 * or the compositor-driven cursor thread's, which is neither. */
static void split_thread(bs_bench_split *s, const bs_bench_os_thread *who, long n)
{
    if (who->compositor)
        bs_bench_split_add_compositor(s, n);
    else
        bs_bench_split_add(s, who->origin, who->ours, n);
}

/* The art cache's counts. A read starts its maxima again, so they are
 * kept in the phase at every read (the return phase reads every frame,
 * ticket 84). */
static void art_read(bs_bench *b, phase *p, bs_textures_counts *art)
{
    bs_textures_read_counts(b->tex, art);
    if (art->upload_max_ms > p->upload_max_ms)
        p->upload_max_ms = art->upload_max_ms;
    if (art->upload_max_any_ms > p->upload_max_any_ms)
        p->upload_max_any_ms = art->upload_max_any_ms;
    if (art->return_make_max_ms > p->return_make_max_ms)
        p->return_make_max_ms = art->return_make_max_ms;
    if (art->return_frame_max_ms > p->return_frame_max_ms)
        p->return_frame_max_ms = art->return_frame_max_ms;
    if (art->return_storage_ms > p->return_storage_ms)
        p->return_storage_ms = art->return_storage_ms;
}

static void phase_end(bs_bench *b, double now)
{
    if (b->cur < 0)
        return;
    phase *p = &b->ph[b->cur];
    p->t1 = now;
    p->cpu1_ms = bs_bench_os_cpu_ms();
    p->gpu1_ms = bs_bench_os_gpu_busy_ms();
    p->io1 = bs_art_io_mark();
    size_t made = 0;
    if (b->artwork && (bs_artwork_busy(b->artwork, &made), made >= p->art_made0))
        p->art_made += made - p->art_made0;
    bs_textures_counts art;
    art_read(b, p, &art);
    p->cards_shown += art.cards_shown - p->art0.cards_shown;
    p->cards_bare += art.cards_bare - p->art0.cards_bare;
    p->card_frames_bare += art.card_frames_bare - p->art0.card_frames_bare;
    p->returns += art.returns - p->art0.returns;
    p->return_frames += art.return_frames - p->art0.return_frames;
    p->return_makes += art.return_makes - p->art0.return_makes;
    double lat[512];
    for (size_t at = p->art0.cards_ready, n; at < art.cards_ready; at += n) {
        n = bs_textures_card_latencies(b->tex, at, art.cards_ready, lat, sizeof lat / sizeof lat[0]);
        if (!n)
            break;
        for (size_t k = 0; k < n; k++)
            dv_push(&p->art_lat, lat[k]);
    }
    bs_bench_os_switches end[MAX_TIDS];
    int en = bs_bench_os_thread_switches(end, MAX_TIDS);
    bool idle = defs[b->cur].idle;
    p->switches_known = en > 0 && p->snap_n > 0;
    bs_bench_split_init(&p->split, (p->t1 - p->t0) / 1000.0);
    for (int i = 0; i < en; i++) {
        long d = switched(p->snap, p->snap_n, &end[i]);
        p->sw_all += d;
        if (end[i].tid == b->main_tid)
            p->sw_main += d;
        if (idle && d > 0) {
            /* Named while they still run. */
            bs_bench_os_thread who;
            bs_bench_os_thread_info(end[i].tid, &who);
            if (end[i].tid == b->main_tid)
                who.ours = true;
            split_thread(&p->split, &who, d);
            note_thread(p, end[i].tid, d, &who);
        }
    }
    /* Ticket 83: a thread that ended during the phase woke at least once;
     * it can't be named any more, so it counts as ours. */
    int gone = en > 0 ? bs_bench_threads_gone(p->snap, p->snap_n, end, en) : 0;
    p->sw_all += gone;
    if (idle && gone > 0) {
        bs_bench_os_thread who = {.name = "(threads that ended in the phase)", .origin = "?", .ours = true};
        bs_bench_split_add(&p->split, who.origin, true, gone);
        note_thread(p, 0, gone, &who);
    }
}

static void set_phase(bs_bench *b, int idx, double now)
{
    phase_end(b, now);
    b->cur = idx;
    if (idx < 0)
        return;
    b->last_phase = idx;
    phase *p = &b->ph[idx];
    p->ran = true;
    p->t0 = now;
    p->grace_ms = idx == P_STANDBY ? b->standby_grace_s * 1000.0 : HIDE_GRACE_MS;
    p->cpu0_ms = bs_bench_os_cpu_ms();
    p->gpu0_ms = bs_bench_os_gpu_busy_ms();
    p->io0 = bs_art_io_mark();
    if (b->artwork)
        bs_artwork_busy(b->artwork, &p->art_made0);
    p->snap_n = bs_bench_os_thread_switches(p->snap, MAX_TIDS);
    p->return_storage_ms = -1;
    bs_textures_read_counts(b->tex, &p->art0); /* and the upload maxima start again */
    b->back_seen = p->art0.return_frames;
}

/* ---- The script --------------------------------------------------------- */

static void add_step(bs_bench *b, double at, step_kind kind, const char *name, int arg)
{
    if (b->nsteps == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 128;
        b->steps = bs_xrealloc(b->steps, b->cap * sizeof *b->steps);
    }
    b->steps[b->nsteps++] = (step){at, kind, name, arg};
}

/* A tap: the Action's press and release (ticket 85: Actions, not keys, so
 * the Household's [keys] can't change what the script does). */
static void tap(bs_bench *b, double t, bs_action a) { add_step(b, t, S_ACT, NULL, (int)a); }
/* A hold, through the core's held-action entry: the Input Mapper's repeat
 * runs as for a held key. */
static void hold(bs_bench *b, double t, bs_action a, double ms)
{
    add_step(b, t, S_HELD_DOWN, NULL, (int)a);
    add_step(b, t + ms, S_HELD_UP, NULL, (int)a);
}
/* The model must be as `e` says at t, or the run stops there (ticket 85).
 * `name` names the step in the failing bar. */
static void expect(bs_bench *b, double t, bs_bench_expect e, const char *name) { add_step(b, t, S_CHECK, name, (int)e); }

/* The Household's tour, in the order that keeps focus predictable. `k` scales
 * the holds and the idle for a short mechanics run. Closed-loop where it
 * matters (ticket 85): each phase starts with a check of the model, each
 * navigation is followed by one, and every Select is preceded by one on the
 * item it means. */
static void build_script(bs_bench *b)
{
    double k = b->short_run ? 0.25 : 1.0;
    double t = 0;
    expect(b, t, BS_BENCH_EXPECT_HOME, "before idle");
    add_step(b, t, S_PHASE, NULL, P_IDLE);
    t += 10000 * k;

    /* Unmeasured: Down to the first row long enough to scroll (ticket 161:
     * on a row of one card nothing moved); with none, home-scroll is
     * skipped and home-fanart starts where focus is. */
    add_step(b, t, S_PHASE, NULL, -1);
    expect(b, t, BS_BENCH_EXPECT_HOME, "before the row for home-scroll");
    add_step(b, t, S_TO_SCROLL_ROW, "Down to the row for home-scroll", 0);
    t += 1000;

    /* Home: along that row (taps, then a long hold so the repeat runs). */
    expect(b, t, BS_BENCH_EXPECT_HOME, "before home-scroll");
    add_step(b, t, S_PHASE, NULL, P_HOME_SCROLL);
    for (int i = 0; i < 6; i++, t += 300)
        tap(b, t, BS_ACTION_RIGHT);
    t += 400;
    hold(b, t, BS_ACTION_RIGHT, 2600 * k);
    t += 2600 * k + 600;
    /* Back along the row, let go at its first card: on a short row the
     * repeat would otherwise go on to the rail (bs_bench_hold_left_done). */
    add_step(b, t, S_HELD_GUARDED, NULL, (int)BS_ACTION_LEFT);
    add_step(b, t + 1600 * k, S_HELD_UP, NULL, (int)BS_ACTION_LEFT);
    t += 1600 * k + 600;
    add_step(b, t, S_SCROLL_END, NULL, 0);

    /* Home: focus moves that change the backdrop (a fanart cross-fade each). */
    expect(b, t, BS_BENCH_EXPECT_HOME, "before home-fanart");
    add_step(b, t, S_PHASE, NULL, P_HOME_FANART);
    for (size_t i = 0; i < bs_bench_fanart_move_count; i++, t += 900)
        tap(b, t, bs_bench_fanart_moves[i]);
    t += 700;

    /* To Movies through the rail (unmeasured). */
    add_step(b, t, S_PHASE, NULL, -1);
    for (int i = 0; i < 40; i++)
        tap(b, t, BS_ACTION_LEFT);
    tap(b, t + 100, BS_ACTION_DOWN);
    expect(b, t + 200, BS_BENCH_EXPECT_RAIL_MOVIES, "Select on the rail's Movies");
    tap(b, t + 200, BS_ACTION_SELECT);
    t += 2500;

    expect(b, t, BS_BENCH_EXPECT_GRID, "before movies-grid");
    add_step(b, t, S_PHASE, NULL, P_MOVIES_GRID);
    /* bs_bench_grid_moves: next20's moves (ticket 163); the Up hold is let
     * go at the grid's top row, so focus never enters the header on a
     * small catalog (ticket 191). */
    for (size_t i = 0; i < bs_bench_grid_move_count; i++) {
        const bs_bench_move *mv = &bs_bench_grid_moves[i];
        if (mv->hold_ms > 0 && mv->guarded) {
            add_step(b, t, S_HELD_GUARDED, NULL, (int)mv->action);
            add_step(b, t + mv->hold_ms * k, S_HELD_UP, NULL, (int)mv->action);
            t += mv->hold_ms * k;
        } else if (mv->hold_ms > 0) {
            hold(b, t, mv->action, mv->hold_ms * k);
            t += mv->hold_ms * k;
        } else {
            tap(b, t, mv->action);
        }
        t += mv->after_ms;
    }

    /* Fast scroll (ticket 31). The grid must be sorted A-Z (the default;
     * the bench refuses to start otherwise, ticket 85). Unmeasured: onto
     * the letter strip from wherever focus is (S_TO_STRIP, ticket 191; the
     * hold Right above usually ends there), up to '#' and Select, back to
     * the top. Then Down held through the whole grid at
     * the key repeat (16 rows a second after 2 s; 12 s reaches about 170
     * rows), then twice: Right to the strip, 8 letters up, Select to jump. */
    add_step(b, t, S_PHASE, NULL, -1);
    add_step(b, t, S_TO_STRIP, "onto the letter strip", 0);
    t += 8 * 80;
    for (int i = 0; i < 27; i++, t += 80)
        tap(b, t, BS_ACTION_UP);
    expect(b, t, BS_BENCH_EXPECT_STRIP_TOP, "Select on the letter strip's '#'");
    tap(b, t, BS_ACTION_SELECT);
    t += 2000;
    expect(b, t, BS_BENCH_EXPECT_GRID, "before fast-scroll");
    add_step(b, t, S_PHASE, NULL, P_FAST_SCROLL);
    hold(b, t, BS_ACTION_DOWN, 12000 * k);
    t += 12000 * k + 1500;
    for (int j = 0; j < 2; j++) {
        for (int i = 0; i < 7; i++, t += 150)
            tap(b, t, BS_ACTION_RIGHT);
        t += 300;
        for (int i = 0; i < 8; i++, t += 150)
            tap(b, t, BS_ACTION_UP);
        t += 300;
        expect(b, t, BS_BENCH_EXPECT_STRIP, j ? "the second letter jump's Select" : "the first letter jump's Select");
        tap(b, t, BS_ACTION_SELECT);
        t += 2000;
    }

    /* Unmeasured: back to the first column of a full row, so the six
     * Rights below stay on Movies (a Right from a row's last poster would
     * enter the strip, and the next Select would jump instead of opening
     * a Movie; ticket 191: on a small catalog the jumps can land on the
     * short last row). */
    add_step(b, t, S_PHASE, NULL, -1);
    expect(b, t, BS_BENCH_EXPECT_GRID, "after the letter jumps");
    add_step(b, t, S_TO_COLUMN0, "to a full row's first column", 0);
    t += 1000;

    /* Pages: open a Movie page, move, open the Menu, close both; three Movies. */
    expect(b, t, BS_BENCH_EXPECT_GRID, "before pages");
    add_step(b, t, S_PHASE, NULL, P_PAGES);
    for (int m = 0; m < 3; m++) {
        expect(b, t, BS_BENCH_EXPECT_GRID, "Select to open a Movie page (pages)");
        tap(b, t, BS_ACTION_SELECT);
        t += 1800;
        expect(b, t, BS_BENCH_EXPECT_MOVIE_PAGE, "the Movie page opened (pages)");
        tap(b, t, BS_ACTION_DOWN);
        t += 500;
        tap(b, t, BS_ACTION_UP);
        t += 500;
        tap(b, t, BS_ACTION_MENU);
        t += 900;
        expect(b, t, BS_BENCH_EXPECT_MENU, "the Menu opened (pages)");
        tap(b, t, BS_ACTION_BACK);
        t += 700;
        expect(b, t, BS_BENCH_EXPECT_MOVIE_PAGE, "the Menu closed (pages)");
        tap(b, t, BS_ACTION_BACK);
        t += 900;
        expect(b, t, BS_BENCH_EXPECT_GRID, "the Movie page closed (pages)");
        tap(b, t, BS_ACTION_RIGHT);
        t += 700;
    }

    /* The way back from playback (ticket 41): on the next three Movies,
     * open the page, Play (its first button) with the stand-in Player
     * (bench_player.h: no file, no display switch), let the playback
     * screen draw every vsync for a few seconds, Stop (stop, then Right
     * and OK in "Stop watching?", ticket 68), and watch the page's first
     * frames back; then close it. When Play shows a message instead (no
     * Movie file reachable), the rest of the phase is skipped and so are
     * its bars (ticket 85). */
    expect(b, t, BS_BENCH_EXPECT_GRID, "before return");
    add_step(b, t, S_PHASE, NULL, P_RETURN);
    for (int m = 0; m < 3; m++) {
        expect(b, t, BS_BENCH_EXPECT_GRID, "Select to open a Movie page (return)");
        tap(b, t, BS_ACTION_SELECT);
        t += 2500;
        expect(b, t, BS_BENCH_EXPECT_PLAY, "Select on the Movie page's Play");
        tap(b, t, BS_ACTION_SELECT);
        t += 5000;
        expect(b, t, BS_BENCH_EXPECT_PLAYING, "playing (return)");
        tap(b, t, BS_ACTION_STOP);
        tap(b, t + 300, BS_ACTION_RIGHT);
        expect(b, t + 600, BS_BENCH_EXPECT_STOP_ASKED, "Select on \"Stop watching?\"'s Stop");
        tap(b, t + 600, BS_ACTION_SELECT);
        t += 600 + 2500;
        expect(b, t, BS_BENCH_EXPECT_MOVIE_PAGE, "back on the Movie page (return)");
        tap(b, t, BS_ACTION_BACK);
        t += 900;
        expect(b, t, BS_BENCH_EXPECT_GRID, "the Movie page closed (return)");
        tap(b, t, BS_ACTION_RIGHT);
        t += 700;
    }
    add_step(b, t, S_RETURN_END, NULL, 0);

    if (b->standby_s > 0) {
        expect(b, t, BS_BENCH_EXPECT_GRID_SCREEN, "before standby");
        add_step(b, t, S_PHASE, NULL, P_STANDBY);
        if (b->dpms) {
            /* The loop lets go of the display (keep_awake.h) before it is
             * turned off: S_HOLD, a loop pass, then S_DPMS. */
            add_step(b, t, S_HOLD, NULL, 1);
            add_step(b, t + DPMS_AFTER_HOLD_MS, S_DPMS, NULL, 0);
        }
        double len = b->standby_s * 1000.0;
        for (double u = 1000; u < len; u += 1000)
            tap(b, t + u, ((int)(u / 1000) & 1) ? BS_ACTION_RIGHT : BS_ACTION_LEFT);
        t += len;
        add_step(b, t, S_PHASE, NULL, -1); /* the TV coming back is not measured */
        if (b->dpms) {
            add_step(b, t, S_DPMS, NULL, 1);
            add_step(b, t, S_HOLD, NULL, 0);
            t += 3000;
        } else {
            add_step(b, t, S_ANNOUNCE, NULL, 0);
            t += 5000;
        }
    }

    expect(b, t, BS_BENCH_EXPECT_GRID_SCREEN, "before hidden");
    add_step(b, t, S_PHASE, NULL, P_HIDDEN);
    add_step(b, t, S_MIN, NULL, 0);
    for (double u = 500; u < 5000 * k + 500; u += 500)
        tap(b, t + u, ((int)(u / 500) & 1) ? BS_ACTION_RIGHT : BS_ACTION_LEFT);
    t += 5000 * k + 800;
    /* The hidden phase ends before the window is restored (ticket 82): a
     * frame drawn once it is visible again is not one drawn while hidden. */
    add_step(b, t, S_PHASE, NULL, -1);
    add_step(b, t, S_RESTORE, NULL, 0);
    add_step(b, t + 100, S_END, NULL, 0);
}

/* An input step: only one that changed the model owes a frame (the
 * input-to-swap latency). */
static void input_sent(bs_bench *b, bs_core *core, uint64_t rev, double now)
{
    if (b->pending_input < 0 && bs_core_model(core)->revision != rev)
        b->pending_input = now;
}

/* Stops the run at step `s` (ticket 85): ticket 80's bar names it. */
static bool stop_at(bs_bench *b, const step *s, const char *what, const char *saw)
{
    snprintf(b->stop_why, sizeof b->stop_why, "%s: expected %s; %s", s->name ? s->name : "a check", what, saw);
    BS_LOG_E("bench", "the script stopped at \"%s\": expected %s; %s", s->name ? s->name : "a check", what, saw);
    return false;
}

/* A check of the model. False stops the run. The playing check is where a
 * Movie without a reachable file shows: Play brings a message instead, and
 * the rest of the return phase is skipped (ticket 85, US-4 C). */
static bool run_check(bs_bench *b, bs_core *core, const step *s)
{
    const bs_screen_model *m = bs_core_model(core);
    char saw[160];
    bs_bench_expect e = (bs_bench_expect)s->arg;
    if (bs_bench_expect_check(m, e, saw, sizeof saw))
        return true;
    if (e == BS_BENCH_EXPECT_PLAYING && m->playback.phase == BS_PLAYBACK_MESSAGE) {
        BS_LOG_W("bench", "Play showed a message (%s): no Movie file is reachable, so the rest of the return phase "
                 "is skipped, and its bars", m->playback.message ? m->playback.message : "no message");
        /* The message, then the page. */
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_BACK, .phase = BS_ACTION_PRESS});
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_BACK, .phase = BS_ACTION_RELEASE});
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_BACK, .phase = BS_ACTION_PRESS});
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_BACK, .phase = BS_ACTION_RELEASE});
        b->return_skipped = true;
        b->skip_until = S_RETURN_END;
        return true;
    }
    return stop_at(b, s, bs_bench_expect_name(e), saw);
}

/* Focus Down to home-scroll's row (ticket 161), checked; with no row long
 * enough, the phase is skipped (its steps, and a skip bar for it). False
 * stops the run. */
static bool to_scroll_row(bs_bench *b, bs_core *core, const step *s)
{
    const bs_screen_model *m = bs_core_model(core);
    int row = bs_bench_scroll_row(m);
    if (row < 0) {
        BS_LOG_W("bench", "no Home row with %d cards: home-scroll is skipped", BS_BENCH_SCROLL_ROW_MIN);
        b->scroll_skipped = true;
        b->skip_until = S_SCROLL_END;
        return true;
    }
    int downs = bs_bench_downs_to_row(m, row);
    char saw[160];
    if (downs < 0) {
        snprintf(saw, sizeof saw, "focus %d/%d", m->focus.section, m->focus.item);
        return stop_at(b, s, "focus on a Home row at or above the one to scroll", saw);
    }
    for (int i = 0; i < downs; i++) {
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_DOWN, .phase = BS_ACTION_PRESS});
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_DOWN, .phase = BS_ACTION_RELEASE});
    }
    m = bs_core_model(core);
    if (bs_bench_downs_to_row(m, row) != 0) {
        snprintf(saw, sizeof saw, "focus %d/%d after %d Downs", m->focus.section, m->focus.item, downs);
        return stop_at(b, s, "focus on the row to scroll", saw);
    }
    BS_LOG_I("bench", "home-scroll runs on Home's row %d (%zu cards)", row, m->sections[row].item_count);
    return true;
}

/* False stops the run. */
static bool run_step(bs_bench *b, bs_core *core, const step *s, double now)
{
    switch (s->kind) {
    case S_PHASE:
        set_phase(b, s->arg, now);
        if (s->arg == P_STANDBY) {
            if (b->dpms)
                printf("bench: STANDBY phase, %d s. Turning the display off with %s. Frames after %.0f s of it count "
                       "against the bar.\n",
                       b->standby_s, bs_bench_os_display_off_how, b->standby_grace_s);
            else
                printf("bench: STANDBY phase, %d s. Turn the TV off NOW%s and back on when the next line says so. Frames "
                       "after %.0f s of it count against the bar.\n",
                       b->standby_s, bs_bench_os_manual_hint, b->standby_grace_s);
            fflush(stdout);
        }
        break;
    case S_ACT: {
        uint64_t rev = bs_core_model(core)->revision;
        bs_core_on_action(core, &(bs_action_event){.action = (bs_action)s->arg, .phase = BS_ACTION_PRESS});
        bs_core_on_action(core, &(bs_action_event){.action = (bs_action)s->arg, .phase = BS_ACTION_RELEASE});
        input_sent(b, core, rev, now);
        break;
    }
    case S_HELD_DOWN: {
        uint64_t rev = bs_core_model(core)->revision;
        bs_core_on_held_action(core, "bench", (bs_action)s->arg, true);
        input_sent(b, core, rev, now);
        break;
    }
    case S_HELD_GUARDED: {
        if (bs_bench_held_done(bs_core_model(core), (bs_action)s->arg))
            break; /* already there: a Left now is the rail, an Up the header */
        uint64_t rev = bs_core_model(core)->revision;
        /* Watched: one repeat a tick, so a hitch's catch-up can't pass
         * the guard before the next poll (ticket 235). */
        bs_core_on_held_action_watched(core, "bench", (bs_action)s->arg);
        b->guarded_hold = s->arg;
        input_sent(b, core, rev, now);
        break;
    }
    case S_HELD_UP:
        if (b->guarded_hold == s->arg)
            b->guarded_hold = -1;
        bs_core_on_held_action(core, "bench", (bs_action)s->arg, false);
        break;
    case S_CHECK:
        return run_check(b, core, s);
    case S_TO_COLUMN0:
    case S_TO_STRIP: {
        /* Closed loop (ticket 191): the next move from the model each time;
         * bounded, and the check after says where it ended. */
        bs_action a;
        for (int i = 0; i < 64; i++) {
            const bs_screen_model *m = bs_core_model(core);
            if (!(s->kind == S_TO_STRIP ? bs_bench_to_strip_move(m, &a) : bs_bench_to_column0_move(m, &a)))
                break;
            bs_core_on_action(core, &(bs_action_event){.action = a, .phase = BS_ACTION_PRESS});
            bs_core_on_action(core, &(bs_action_event){.action = a, .phase = BS_ACTION_RELEASE});
        }
        break;
    }
    case S_RETURN_END:
    case S_SCROLL_END:
        b->skip_until = -1;
        break;
    case S_TO_SCROLL_ROW:
        return to_scroll_row(b, core, s);
    case S_MIN:
        BS_LOG_I("bench", "minimising the window");
        SDL_MinimizeWindow(b->win);
        break;
    case S_RESTORE:
        SDL_RestoreWindow(b->win);
        break;
    case S_HOLD:
        b->display_off = s->arg != 0;
        break;
    case S_DPMS:
        if (s->arg)
            bs_bench_os_display_on(b->win);
        else
            bs_bench_os_display_off(b->win);
        break;
    case S_ANNOUNCE:
        printf("bench: standby phase over: turn the TV back on now.\n");
        fflush(stdout);
        break;
    case S_END:
        set_phase(b, -1, now);
        b->complete = true;
        break;
    }
    return true;
}

static const bs_model_screen *top_screen(const bs_screen_model *m)
{
    return m->screen_count ? &m->screens[m->screen_count - 1] : NULL;
}

/* Before the script (ticket 85): both grids sorted A-Z with no filter, or
 * the bench refuses to start. False refuses. */
static bool grids_ready(bs_bench *b, bs_core *core)
{
    static const char *const grids[][2] = {{"movies", "Movies"}, {"series", "Series"}};
    for (size_t i = 0; i < sizeof grids / sizeof grids[0]; i++) {
        bool az = false, unwatched = false;
        const char *label = NULL;
        if (!bs_core_grid_saved(core, grids[i][0], &az, &label, &unwatched))
            continue; /* no stores: no Home with cards either, and the cold start says so */
        if (bs_bench_grid_refuses(grids[i][1], az, label, unwatched, b->stop_why, sizeof b->stop_why)) {
            BS_LOG_E("bench", "refusing to start: %s", b->stop_why);
            printf("bench: refusing to start: %s.\n", b->stop_why);
            fflush(stdout);
            return false;
        }
    }
    return true;
}

bool bs_bench_poll(bs_bench *b, bs_core *core, double now)
{
    if (b->gave_up || b->refused)
        return false;
    bs_bench_player_poll(core); /* the stand-in Player's first frame (ticket 41) */
    if (b->base < 0) {
        uint64_t rev = bs_core_model(core)->revision;
        if (rev != b->seen_rev) {
            b->seen_rev = rev;
            b->rev_changed_at = now;
        }
        bool quiet = now - b->rev_changed_at >= QUIET_BEFORE_SCRIPT_MS &&
                     (!b->have_prev || now - b->last_swap >= IDLE_SETTLE_MS);
        bool settled = now >= b->cold_abs + SETTLE_AFTER_HOME_MS &&
                       (quiet || now >= b->cold_abs + QUIET_GIVE_UP_AFTER_HOME_MS);
        /* Once settled, the wait for the Artwork Pipeline holds even if
         * its art moves the frames again. */
        if (b->cold_ms >= 0 && (settled || b->art_wait_from >= 0)) {
            /* Ticket 256: idle measures idle, so the Artwork Pipeline goes
             * quiet first (bs_bench_art_gate_for; capped). */
            size_t made = 0;
            bool busy = b->artwork && bs_artwork_busy(b->artwork, &made);
            if (b->art_wait_from < 0) {
                b->art_wait_from = now;
                b->art_wait_made0 = made;
            }
            bs_bench_art_gate gate = bs_bench_art_gate_for(b->artwork != NULL, busy, now - b->art_wait_from);
            if (gate == BS_BENCH_ART_WAIT) {
                b->art_next_poll = now + ART_POLL_MS;
                return true;
            }
            b->art_waited_ms = now - b->art_wait_from;
            b->art_wait_made = made - b->art_wait_made0;
            b->art_capped = gate == BS_BENCH_ART_GO_BUSY;
            if (b->artwork)
                BS_LOG_I("bench", "waited %.1f s for the Artwork Pipeline before idle, %zu images made meanwhile%s",
                         b->art_waited_ms / 1000, b->art_wait_made,
                         b->art_capped ? "; still busy at the cap, idle runs anyway" : "");
            if (!grids_ready(b, core)) {
                b->refused = true;
                return false;
            }
            b->base = now;
            b->writes0 = b->writes1 = bs_core_household_writes(core);
            b->writes_known = true;
            build_script(b);
            BS_LOG_I("bench", "script starts: %zu steps%s", b->nsteps,
                     quiet ? "" : " (gave up waiting for the model and the frames to hold still)");
        } else if (b->cold_ms < 0 && now - b->t_create > COLD_START_GIVE_UP_MS) {
            BS_LOG_E("bench", "no Home with cards after %.0f s: sync the catalog first (--sync-once)",
                     COLD_START_GIVE_UP_MS / 1000);
            b->gave_up = true;
            return false;
        }
        return true;
    }
    if (b->guarded_hold >= 0 && bs_bench_held_done(bs_core_model(core), (bs_action)b->guarded_hold)) {
        /* The row's first card (Left) or the grid's top row (Up): let go
         * before the next repeat (62.5 ms apart at the fastest; the loop
         * polls every pass, and a watched hold sends at most one repeat a
         * tick, ticket 235) takes it to the rail or the header. */
        bs_core_on_held_action(core, "bench", (bs_action)b->guarded_hold, false);
        b->guarded_hold = -1;
    }
    bool go = true;
    while (go && b->next < b->nsteps && now >= b->base + b->steps[b->next].at) {
        const step *s = &b->steps[b->next++];
        /* A skipped stretch (Play showed a message, no row to scroll):
         * its steps aren't run. */
        if (b->skip_until >= 0 && s->kind != (step_kind)b->skip_until)
            continue;
        go = run_step(b, core, s, now) && s->kind != S_END;
    }
    b->writes1 = bs_core_household_writes(core);
    return go;
}

bool bs_bench_display_off(const bs_bench *b) { return b && b->display_off; }

double bs_bench_next_deadline_ms(const bs_bench *b)
{
    if (b->gave_up)
        return -1;
    if (b->base < 0) {
        if (b->cold_ms < 0)
            return b->t_create + COLD_START_GIVE_UP_MS;
        double due = b->cold_abs + SETTLE_AFTER_HOME_MS;
        if (b->rev_changed_at + QUIET_BEFORE_SCRIPT_MS > due)
            due = b->rev_changed_at + QUIET_BEFORE_SCRIPT_MS;
        if (b->have_prev && b->last_swap + IDLE_SETTLE_MS > due)
            due = b->last_swap + IDLE_SETTLE_MS;
        double cap = b->cold_abs + QUIET_GIVE_UP_AFTER_HOME_MS;
        /* Settled, and waiting for the Artwork Pipeline (ticket 256): ask
         * it again in a moment (its wake comes per image, not when it goes
         * quiet). */
        if (b->art_wait_from >= 0)
            return b->art_next_poll;
        return due < cap ? due : cap;
    }
    return b->next < b->nsteps ? b->base + b->steps[b->next].at : -1;
}

/* ---- Create / hooks ----------------------------------------------------- */

/* Sleeps, keeping the window's messages moving (Windows calls a window
 * that doesn't take them for 5 s hung). */
static void pause_ms(double ms)
{
    double until = bs_mono_ms() + ms;
    for (double left = ms; left > 0; left = until - bs_mono_ms()) {
        SDL_PumpEvents();
        SDL_Delay((Uint32)(left < 250 ? ceil(left) : 250));
    }
}

/* The driver baseline (bench_rules.h): BIGSCREEN_BENCH_DRIVER_BASELINE, or
 * a sample of this process with one plain GL window and context, before
 * the renderer (and its upload context) and the workers exist. */
static void driver_baseline(bs_bench *b)
{
    const char *e = bs_switch_text("BIGSCREEN_BENCH_DRIVER_BASELINE");
    if (e) {
        if (bs_bench_parse_driver_baseline(e, &b->drv_base)) {
            b->base_from = "BIGSCREEN_BENCH_DRIVER_BASELINE";
            BS_LOG_I("bench", "driver baseline from BIGSCREEN_BENCH_DRIVER_BASELINE: %d threads, %.2f/s",
                     b->drv_base.threads, b->drv_base.rate);
            return;
        }
        BS_LOG_W("bench", "BIGSCREEN_BENCH_DRIVER_BASELINE=\"%s\" isn't \"threads=<n>,rate=<per s>\": "
                 "measuring it here", e);
    }
    double t0 = bs_mono_ms();
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(b->win);
    pause_ms(DRIVER_BASELINE_SETTLE_MS);
    static bs_bench_os_switches start[MAX_TIDS], end[MAX_TIDS];
    int sn = bs_bench_os_thread_switches(start, MAX_TIDS);
    double s0 = bs_mono_ms();
    pause_ms(b->short_run ? DRIVER_BASELINE_SHORT_MS : DRIVER_BASELINE_MS);
    int en = bs_bench_os_thread_switches(end, MAX_TIDS);
    double s1 = bs_mono_ms();
    b->base_pause_ms = s1 - t0;
    b->pause_from = t0;
    b->pause_to = s1;
    bs_cold_pause(t0, s1); /* the later stages leave it out too */
    if (!sn || !en) {
        BS_LOG_W("bench", "driver baseline unknown: the OS wouldn't list the threads");
        return;
    }
    bs_bench_split_init(&b->base_split, (s1 - s0) / 1000.0);
    for (int i = 0; i < en; i++) {
        long d = switched(start, sn, &end[i]);
        if (d <= 0)
            continue;
        bs_bench_os_thread who;
        bs_bench_os_thread_info(end[i].tid, &who);
        if (end[i].tid == b->main_tid)
            who.ours = true;
        split_thread(&b->base_split, &who, d);
    }
    b->drv_base = bs_bench_split_driver(&b->base_split);
    b->base_from = "in-process";
    BS_LOG_I("bench", "driver baseline (one plain GL window and context, %.1f s): %d driver/OS threads at >= %.0f/s, "
             "%.2f/s in all",
             b->base_split.secs, b->drv_base.threads, BS_BENCH_DRIVER_ACTIVE_PER_S, b->drv_base.rate);
}

bs_bench *bs_bench_create(SDL_Window *window, bool owns_frames, const char *pacing, const char *pacing_json)
{
    bs_bench *b = bs_xcalloc(1, sizeof *b);
    b->win = window;
    b->owns = owns_frames;
    b->pacing = pacing;
    b->pacing_json = pacing_json;
    b->base = -1;
    b->cold_ms = -1;
    b->cur = -1;
    b->last_phase = -1;
    b->art_wait_from = -1;
    b->skip_until = -1;
    b->guarded_hold = -1;
    b->adapter_join = b->adapter_done = -1;
    b->pending_input = -1;
    b->last_q = -1;
    const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    b->hz = dm && dm->refresh_rate > 1 ? dm->refresh_rate : 60.0;
    b->period_ms = 1000.0 / b->hz;
    b->short_run = bs_switch_on("BIGSCREEN_BENCH_SHORT");
    const char *e = bs_switch_text("BIGSCREEN_BENCH_STANDBY_S");
    b->standby_s = e ? atoi(e) : 0;
    b->dpms = bs_switch_on("BIGSCREEN_BENCH_DPMS");
    e = bs_switch_text("BIGSCREEN_BENCH_STANDBY_GRACE_S");
    b->standby_grace_s = e ? atof(e) : (b->dpms ? HIDE_GRACE_MS / 1000.0 : 15.0);
    e = bs_switch_text("BIGSCREEN_BENCH_JSON");
    b->json_path = bs_xstrdup(e ? e : "bigscreen-bench.json");

    b->timer_queries = epoxy_gl_version() >= 33 || epoxy_has_gl_extension("GL_ARB_timer_query");
    if (b->timer_queries)
        for (int i = 0; i < QRING; i++)
            glGenQueries(1, &b->q[i].id);
    e = bs_switch_text("BIGSCREEN_BENCH_LAYERS");
    b->layers = b->timer_queries && e && strcmp(e, "0") != 0;
    if (b->layers) {
        int level = atoi(e) >= 2 ? 2 : 1;
        bs_gfx_prof_enable(level);
        b->ncols = level >= 2 ? BS_GFX_LAYER_COUNT : BS_GFX_LAYER_COARSE;
    }
    e = bs_switch_text("BIGSCREEN_BENCH_TRACE");
    if (e)
        b->trace_path = bs_xstrdup(e);
    /* Ticket 251: the clock is the drawing GPU's (cheap here: EGL and sysfs;
     * NVML starts on its own thread). */
    bs_bench_os_gpu_select((const char *)glGetString(GL_VENDOR), (const char *)glGetString(GL_RENDERER));
    b->capacity = bs_switch_on("BIGSCREEN_BENCH_CAPACITY");
    if (b->capacity) {
        bs_bench_os_gpu_clocks(&b->clocks);
        if (b->clocks.known)
            BS_LOG_I("bench", "capacity diagnostic: GPU clock limits %.0f-%.0f MHz (hardware %.0f-%.0f, %s)",
                     b->clocks.min_mhz, b->clocks.max_mhz, b->clocks.floor_mhz, b->clocks.top_mhz, b->clocks.driver);
        else
            BS_LOG_I("bench", "capacity diagnostic: the GPU clock isn't readable here");
    }

    b->main_tid = bs_bench_os_main_thread_id();
    driver_baseline(b);
    b->t_create = bs_mono_ms();
    set_phase(b, P_LOAD, b->t_create);
    BS_LOG_I("bench", "%.3f Hz (%.2f ms budget), pacing %s, timer queries %s", b->hz, b->period_ms,
             b->owns ? "from the frame callback" : "by swap interval 1", b->timer_queries ? "on" : "unavailable");
    return b;
}

void bs_bench_set_adapter(bs_bench *b, double join_ms, double done_ms)
{
    b->adapter_join = join_ms;
    b->adapter_done = done_ms;
}

void bs_bench_set_artwork(bs_bench *b, bs_artwork *art) { b->artwork = art; }

void bs_bench_set_textures(bs_bench *b, bs_textures *tex)
{
    b->tex = tex;
    if (b->cur >= 0)
        bs_textures_read_counts(tex, &b->ph[b->cur].art0);
}

void bs_bench_destroy(bs_bench *b)
{
    if (!b)
        return;
    if (b->timer_queries && !b->no_gl)
        for (int i = 0; i < QRING; i++)
            glDeleteQueries(1, &b->q[i].id);
    for (int i = 0; i < P_COUNT; i++) {
        bs_bench_frames_free(&b->ph[i].fr);
        bs_bench_frames_free(&b->ph[i].back.fr);
        free(b->ph[i].cb_int.v);
        free(b->ph[i].cpu.v);
        free(b->ph[i].gpu.v);
        free(b->ph[i].tot.v);
        free(b->ph[i].mhz.v);
        free(b->ph[i].lat.v);
        free(b->ph[i].art_lat.v);
        for (int l = 0; l < BS_GFX_LAYER_COUNT; l++)
            free(b->ph[i].layer[l].v);
    }
    free(b->up_t0.v);
    free(b->up_t1.v);
    free(b->steps);
    free(b->trace);
    free(b->pres);
    free(b->trace_path);
    free(b->json_path);
    free(b);
}

void bs_bench_frame_begin(bs_bench *b)
{
    b->fr_t0 = bs_mono_ms();
    b->fr_phase = b->cur;
    b->cb_at_begin = b->cb_last;
    b->cb_begin_valid = b->cb_valid;
    b->q_active = false;
    if (b->layers)
        bs_gfx_prof_frame_begin(b->cur < 0 ? -1 : b->cur + P_COUNT * (int)b->trace_n); /* phase, trace index */
    if (b->timer_queries && !b->q[b->qi].busy) {
        if (!b->fake_q)
            glBeginQuery(GL_TIME_ELAPSED, b->q[b->qi].id);
        b->q_active = true;
    }
}

void bs_bench_frame_end(bs_bench *b)
{
    b->fr_cpu = bs_mono_ms() - b->fr_t0;
    if (b->layers)
        bs_gfx_prof_frame_end();
    if (b->q_active) {
        if (!b->fake_q)
            glEndQuery(GL_TIME_ELAPSED);
        b->q[b->qi].busy = true;
        b->q[b->qi].phase = b->fr_phase;
        b->q[b->qi].cpu = b->fr_cpu;
        b->q[b->qi].frame = b->trace_path || b->pres_on ? (long)b->swaps : -1;
        b->q[b->qi].mhz = -1;
        b->last_q = b->qi;
        b->qi = (b->qi + 1) % QRING;
        b->q_active = false;
    }
}

static void layer_result(void *ctx, int tag, const double ms[BS_GFX_LAYER_COUNT])
{
    bs_bench *b = ctx;
    if (tag < 0)
        return;
    int ph = tag % P_COUNT;
    size_t frame = (size_t)(tag / P_COUNT);
    for (int l = 0; l < BS_GFX_LAYER_COUNT; l++) {
        dv_push(&b->ph[ph].layer[l], ms[l]);
        if (b->trace_path && frame < b->trace_n)
            b->trace[frame].layer[l] = (float)ms[l];
    }
}

static double mean(const dv *d)
{
    double sum = 0;
    for (size_t k = 0; k < d->n; k++)
        sum += d->v[k];
    return d->n ? sum / (double)d->n : NAN;
}

/* The phase's GPU busy for this process (bench_os.h) a frame drawn, ms;
 * NAN when unknown. */
static double gpu_busy_per_frame(const phase *p)
{
    if (p->gpu0_ms < 0 || p->gpu1_ms < 0 || p->frames <= 0)
        return NAN;
    return (p->gpu1_ms - p->gpu0_ms) / (double)p->frames;
}

static void poll_queries(bs_bench *b)
{
    if (b->layers)
        bs_gfx_prof_poll(layer_result, b);
    double c0, c1;
    while (b->layers && b->trace_path && bs_gfx_prof_upload_span_cpu(b->up_k, &c0, &c1)) {
        dv_push(&b->up_t0, c0 - b->t_create);
        dv_push(&b->up_t1, c1 - b->t_create);
        b->up_k++;
    }
    for (int i = 0; i < QRING; i++) {
        qslot *s = &b->q[i];
        if (!s->busy)
            continue;
        GLuint64 ns = 0;
        if (b->fake_q) {
            double ms = 0;
            if (!b->fake_q(b->fake_ctx, s->frame, &ms))
                continue;
            ns = (GLuint64)(ms * 1e6 + 0.5);
        } else {
            GLint ready = 0;
            glGetQueryObjectiv(s->id, GL_QUERY_RESULT_AVAILABLE, &ready);
            if (!ready)
                continue;
            glGetQueryObjectui64v(s->id, GL_QUERY_RESULT, &ns);
        }
        s->busy = false;
        if (b->trace_path && s->frame >= 0 && (size_t)s->frame < b->trace_n)
            b->trace[s->frame].gpu = (double)ns / 1e6;
        if (b->pres_on && s->frame >= 0 && (size_t)s->frame < b->pres_n)
            b->pres[s->frame].gpu_ms = (double)ns / 1e6;
        if (s->phase >= 0) {
            phase *p = &b->ph[s->phase];
            dv_push(&p->gpu, (double)ns / 1e6);
            dv_push(&p->tot, s->cpu + (double)ns / 1e6);
            if (s->mhz > 0)
                dv_push(&p->mhz, s->mhz);
        }
    }
}

/* A callback stamp (32-bit ms) on the bench's clock: the nearest such time
 * to the bench's start, so the wrap every 49.7 days doesn't matter. */
static double cb_since_start(const bs_bench *b, uint32_t stamp)
{
    return (double)(int32_t)(stamp - (uint32_t)(uint64_t)b->t_create) - fmod(b->t_create, 1.0);
}

void bs_bench_swapped(bs_bench *b, double now, const bs_screen_model *model)
{
    /* The GPU's clock while it runs the frame just swapped (ticket 42):
     * sampled now, as at the frame's end it is often still waking up. */
    if (b->last_q >= 0) {
        b->q[b->last_q].mhz = bs_bench_os_gpu_mhz(&b->gpu_max_mhz);
        b->last_q = -1;
    }

    if (b->cold_ms < 0) {
        const bs_model_screen *top = top_screen(model);
        bool cards = false;
        if (top && top->kind == BS_SCREEN_home)
            for (size_t i = 0; i < model->section_count; i++)
                cards = cards || model->sections[i].item_count > 0;
        if (cards) {
            /* Not the baseline's sample, but whatever of the core's opening
             * it hid (ticket 86): the core is joined right after the
             * workers stage. */
            const bs_bench_join joins[] = {{b->adapter_join, b->adapter_done},
                                           {bs_cold_at_ms(BS_COLD_WORKERS), bs_cold_at_ms(BS_COLD_CORE)}};
            b->cold_hidden_ms = bs_bench_cold_hidden_ms(b->pause_from, b->pause_to, joins, 2);
            b->cold_ms = bs_bench_os_since_start_ms() - b->base_pause_ms + b->cold_hidden_ms;
            b->cold_abs = now;
            BS_LOG_I("bench", "first Home frame with cards, %.0f ms after the process started (less the baseline's "
                     "sample, plus %.0f ms of the Display adapter's and the core's opening it hid)", b->cold_ms,
                     b->cold_hidden_ms);
        }
    }

    if (b->cur >= 0) {
        phase *p = &b->ph[b->cur];
        p->frames++;
        if (SDL_GetWindowFlags(b->win) & SDL_WINDOW_FULLSCREEN)
            p->fs_frames++;
        dv_push(&p->cpu, b->fr_cpu);
        if (now >= p->t0 + p->grace_ms) {
            p->late_frames++;
            if (defs[b->cur].idle || defs[b->cur].silent)
                BS_LOG_I("bench", "a frame was drawn %.0f ms into %s (screen %d, revision %llu)", now - p->t0,
                         defs[b->cur].name, top_screen(model) ? (int)top_screen(model)->kind : -1,
                         (unsigned long long)model->revision);
        }
        bool continuous = b->have_prev && !b->slept;
        b->burst = bs_bench_run_place(b->burst, continuous);
        /* Slots, missed vsyncs, the frame rate's intervals (bench_rules.h). */
        if (continuous)
            bs_bench_frames_add(&p->fr, b->period_ms, now - b->last_swap, b->burst, b->owns);
        /* The compositor's stamps: the callback a frame starts after answers
         * the frame before it, stamped when that one reached the screen, so
         * two stamps one frame apart are the presentation interval of the two
         * frames before. KWin's first stamps after an idle stretch are off by
         * up to 100 ms, so only the steady state (fourth frame of a run on)
         * counts. Reported only, as the JSON's callback_interval_* (the
         * interval columns and the frame rate bar use swap-to-swap). */
        if (b->owns && b->cb_begin_valid && b->cb_prev_valid && b->prev_continuous && b->burst >= 4) {
            double c = (double)(uint32_t)(b->cb_at_begin - b->cb_at_prev);
            dv_push(&p->cb_int, c);
            p->cb_slots++;
        }
        if (b->pending_input >= 0)
            dv_push(&p->lat, now - b->pending_input);
        /* Ticket 84: a frame inside textures.h's return window (its count
         * moved since the last read) is one of the frames back. */
        if (b->cur == P_RETURN && b->tex) {
            bs_textures_counts art;
            art_read(b, p, &art);
            if (art.return_frames > b->back_seen)
                bs_bench_back_add(&p->back, continuous ? now - b->last_swap : -1, b->period_ms, b->burst, b->owns);
            b->back_seen = art.return_frames;
        }
    }
    if (b->trace_path) {
        if (b->trace_n == b->trace_cap) {
            b->trace_cap = b->trace_cap ? b->trace_cap * 2 : 1024;
            b->trace = bs_xrealloc(b->trace, b->trace_cap * sizeof *b->trace);
        }
        b->trace[b->trace_n++] = (trace_rec){.phase = b->cur, .begin = b->fr_t0 - b->t_create, .cpu = b->fr_cpu,
                                             .swap = now - b->t_create, .gpu = -1,
                                             .interval = b->have_prev && !b->slept ? now - b->last_swap : -1, .w0 = b->w0 - b->t_create, .w1 = b->w1 - b->t_create, .post = b->fr_t0 - b->w1,
                                             .cb = b->owns && b->cb_begin_valid ? cb_since_start(b, b->cb_at_begin) : -1,
                                             .draws = bs_gfx_last_frame_draws()};
    }
    if (b->pres_on) {
        if (b->pres_n == b->pres_cap) {
            b->pres_cap = b->pres_cap ? b->pres_cap * 2 : 1024;
            b->pres = bs_xrealloc(b->pres, b->pres_cap * sizeof *b->pres);
        }
        bool continuous = b->have_prev && !b->slept;
        b->pres[b->pres_n++] = (bs_bench_present){.phase = b->cur, .run = b->cur >= 0 ? b->burst : continuous ? 2 : 1,
                                                  .swap_ms = now - b->t_create, .gpu_ms = -1, .time_ms = -1};
    }
    /* After this frame's trace and presentation records exist, so a query
     * already done at the swap (the swap waited for the screen) lands in
     * them, and so do its layer times (Codex UX5). */
    if (b->timer_queries)
        poll_queries(b);
    b->swaps++;
    b->pending_input = -1;
    b->prev_continuous = b->have_prev && !b->slept;
    b->have_prev = true;
    b->last_swap = now;
    b->slept = false;
    b->cb_at_prev = b->cb_at_begin;
    b->cb_prev_valid = b->cb_begin_valid;
}

void bs_bench_slept(bs_bench *b)
{
    b->slept = true;
    if (b->cur >= 0)
        b->ph[b->cur].sleeps++;
}
void bs_bench_waited(bs_bench *b, double t0, double t1)
{
    b->w0 = t0;
    b->w1 = t1;
}

void bs_bench_wake(bs_bench *b, double t0, double t1)
{
    if (b->cur < 0)
        return;
    phase *p = &b->ph[b->cur];
    p->wakes++;
    if (t1 - t0 > p->wake_max_ms)
        p->wake_max_ms = t1 - t0;
}

void bs_bench_set_presentation(bs_bench *b, bool on) { b->pres_on = on; }

void bs_bench_presented(void *user, const bs_pacer_presented *pr)
{
    bs_bench *b = user;
    if (!b->pres_on || pr->frame >= b->pres_n)
        return;
    bs_bench_present *r = &b->pres[pr->frame];
    r->state = pr->presented ? BS_BENCH_PRESENT_SHOWN : BS_BENCH_PRESENT_DISCARDED;
    r->time_ms = pr->time_ms >= 0 ? pr->time_ms - b->t_create : -1;
    r->refresh_ms = pr->refresh_ms;
    r->msc = (unsigned long long)pr->msc;
    r->flags = pr->flags;
}

void bs_bench_frame_callback(void *user, uint32_t time_ms)
{
    bs_bench *b = user;
    b->cb_last = time_ms;
    b->cb_valid = true;
}

/* ---- Report (bench_report.h) ------------------------------------------- */

/* Step 1 of 3: what the run measured, as the report's results struct. */
static void fill_results(bs_bench *b, bs_bench_results *r, const char *backend, const char *gl_renderer, int fb_w,
                         int fb_h)
{
    _Static_assert(P_COUNT == BS_BENCH_REPORT_PHASES, "the report's phases are the bench's");
    _Static_assert(TOP_THREADS <= BS_BENCH_REPORT_THREADS, "the report keeps every thread the bench names");
    r->backend = backend;
    r->gl_renderer = gl_renderer;
    r->fb_w = fb_w;
    r->fb_h = fb_h;
    r->hz = b->hz;
    r->budget_ms = b->period_ms;
    r->pacing = b->pacing;
    r->pacing_json = b->pacing_json;
    r->timer_queries = b->timer_queries;
    r->owns = b->owns;
    r->pres_on = b->pres_on;
    r->layers = b->layers;
    r->ncols = b->ncols;
    r->main_tid = b->main_tid;
    r->cold_ms = b->cold_ms;
    r->cold_hidden_ms = b->cold_hidden_ms;
    r->base_pause_ms = b->base_pause_ms;
    for (int s = 0; s < BS_COLD_COUNT; s++) {
        double ms = bs_cold_ms((bs_cold_stage)s);
        if (ms < 0)
            continue;
        r->stage_name[r->stage_n] = bs_cold_name((bs_cold_stage)s);
        r->stage_ms[r->stage_n++] = ms;
    }
    r->store_known = bs_art_store_read_current(&r->store);
    r->base_from = b->base_from;
    r->drv_base = b->drv_base;
    r->base_split = b->base_split;
    for (int i = 0; i < P_COUNT; i++) {
        phase *p = &b->ph[i];
        bs_bench_phase_result *o = &r->ph[i];
        o->name = defs[i].name;
        o->what = defs[i].what;
        o->animating = defs[i].animating;
        o->silent = defs[i].silent;
        o->idle = defs[i].idle;
        o->is_return = i == P_RETURN;
        o->ran = p->ran;
        if (!p->ran)
            continue;
        o->secs = (p->t1 - p->t0) / 1000.0;
        o->frames = p->frames;
        o->late_frames = p->late_frames;
        o->fs_frames = p->fs_frames;
        o->swap_intervals = (long)p->fr.iv_n;
        o->slots = p->fr.slots;
        o->missed = p->fr.missed;
        o->runs = p->fr.runs;
        o->runs_start_missed = p->fr.runs_start_missed;
        o->start_missed = p->fr.start_missed;
        o->start_slots = p->fr.start_slots;
        o->fps_intervals = p->fr.fps_intervals;
        o->i50 = bs_bench_pct(p->fr.iv, p->fr.iv_n, 50);
        o->i99 = bs_bench_pct(p->fr.iv, p->fr.iv_n, 99);
        o->missed_pct = bs_bench_frames_missed_pct(&p->fr);
        o->fps = bs_bench_frames_fps(&p->fr, true);
        o->fps_all = bs_bench_frames_fps(&p->fr, false);
        o->cb_intervals = p->cb_slots;
        o->cb50 = pct(&p->cb_int, 50);
        o->cb99 = pct(&p->cb_int, 99);
        o->c50 = pct(&p->cpu, 50);
        o->c95 = pct(&p->cpu, 95);
        o->g95 = pct(&p->gpu, 95);
        o->t95 = pct(&p->tot, 95);
        o->tot_n = (long)p->tot.n;
        o->l50 = pct(&p->lat, 50);
        o->l99 = pct(&p->lat, 99);
        o->cpu_pct = bs_bench_cpu_pct(p->cpu1_ms - p->cpu0_ms, p->t1 - p->t0);
        o->sw_s = o->secs > 0 ? (double)p->sw_all / o->secs : 0;
        o->sw_all = p->sw_all;
        o->sw_main = p->sw_main;
        o->wakes = p->wakes;
        o->sleeps = p->sleeps;
        o->wake_max_ms = p->wake_max_ms;
        o->cards_shown = p->cards_shown;
        o->cards_bare = p->cards_bare;
        o->card_frames_bare = p->card_frames_bare;
        o->art_ready_n = p->art_lat.n;
        o->rdy50 = pct(&p->art_lat, 50);
        o->rdy95 = pct(&p->art_lat, 95);
        o->rdymax = pct(&p->art_lat, 100);
        o->wait95 = wait_all(&p->art_lat, p->cards_shown, p->cards_bare, 95);
        o->wait99 = wait_all(&p->art_lat, p->cards_shown, p->cards_bare, 99);
        o->upload_max_ms = p->upload_max_ms;
        o->upload_max_any_ms = p->upload_max_any_ms;
        o->returns = p->returns;
        o->return_frames = p->return_frames;
        o->return_makes = p->return_makes;
        o->return_make_max_ms = p->return_make_max_ms;
        o->return_frame_max_ms = p->return_frame_max_ms;
        o->return_storage_ms = p->return_storage_ms;
        bs_bench_back_end(&p->back); /* a run's first interval still waiting (ticket 167) */
        o->art_made = p->art_made;
        o->back_frames = p->back.frames;
        o->back_intervals = p->back.fr.intervals;
        o->back_missed = p->back.fr.missed;
        o->back_longest_ms = p->back.longest_ms;
        o->io_any = p->io1 != p->io0;
        bs_art_io_summarize_marks(p->io0, p->io1, false, &o->io);
        o->switches_known = p->switches_known;
        o->split = p->split;
        o->top_n = p->top_n;
        for (int k = 0; k < p->top_n; k++) {
            bs_bench_thread_row *t = &o->top[k];
            t->tid = p->top[k].tid;
            t->n = p->top[k].n;
            snprintf(t->name, sizeof t->name, "%s", p->top[k].who.name);
            snprintf(t->origin, sizeof t->origin, "%s", p->top[k].who.origin);
            t->ours = p->top[k].who.ours;
            t->compositor = p->top[k].who.compositor;
        }
        if (b->pres_on)
            bs_bench_present_summarize(b->pres, b->pres_n, i, &o->ps);
        o->gpu_busy_per_frame = gpu_busy_per_frame(p);
        o->gpu_mean = mean(&p->gpu);
        o->mhz_n = (long)p->mhz.n;
        o->mhz_mean = p->mhz.n ? mean(&p->mhz) : NAN;
        o->mhz_p50 = pct(&p->mhz, 50);
        o->layer_any = p->layer[0].n > 0;
        for (int l = 0; l < b->ncols && l < BS_GFX_LAYER_COUNT; l++) {
            o->layer_mean[l] = mean(&p->layer[l]);
            o->layer_p95[l] = pct(&p->layer[l], 95);
        }
    }
    bs_art_io_summarize_marks(0, SIZE_MAX, true, &r->io_all); /* the whole run, the pipeline's checks at start included */
    r->return_skipped = b->return_skipped;
    r->art_known = b->artwork != NULL && b->art_wait_from >= 0;
    r->art_waited_ms = b->art_waited_ms;
    r->art_wait_made = b->art_wait_made;
    r->art_capped = b->art_capped;
    if (b->scroll_skipped) {
        snprintf(b->scroll_skip_note, sizeof b->scroll_skip_note, "no Home row with %d cards to scroll",
                 BS_BENCH_SCROLL_ROW_MIN);
        r->ph[P_HOME_SCROLL].skipped = b->scroll_skip_note;
    }
    r->player_loads = bs_bench_player_loads();
    r->gpu_max_mhz = b->gpu_max_mhz;
    r->capacity = b->capacity;
    r->clocks = b->clocks;
    r->standby_s = b->standby_s;
    r->writes_known = b->writes_known;
    r->writes0 = b->writes0;
    r->writes1 = b->writes1;
    r->complete = b->complete;
    r->gave_up = b->gave_up;
    r->stop_note = b->stop_note;
    r->switches_label = bs_bench_os_switches_label;
    r->wakeup_bar = bs_bench_os_wakeup_bar;
    r->gpu_clock_hint = bs_bench_os_gpu_clock_hint;
    r->gpu_clock_source = b->clock_source ? b->clock_source : bs_bench_os_gpu_clock_source();
}

/* BIGSCREEN_BENCH_TRACE: one line per frame drawn. */
static void write_trace(const bs_bench *b)
{
    bs_osfile_replace trace;
    if (bs_osfile_replace_begin(&trace, b->trace_path, 0666) != 0)
        return;
    FILE *tf = trace.file;
    fprintf(tf, "phase begin_ms cpu_ms gpu_ms swap_ms interval_ms wait_from_ms wait_to_ms callback_stamp_ms\n");
    for (size_t i = 0; i < b->trace_n; i++) {
        const trace_rec *t = &b->trace[i];
        fprintf(tf, "%s %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f", t->phase >= 0 ? defs[t->phase].name : "-", t->begin,
                t->cpu, t->gpu, t->swap, t->interval, t->w0, t->w1, t->cb);
        fprintf(tf, " draws=%ld post_ms=%.2f", t->draws, t->post);
        for (int l = 0; b->layers && l < b->ncols; l++)
            fprintf(tf, " %s=%.2f", bs_gfx_layer_names[l], t->layer[l]);
        if (b->layers) { /* the upload thread's batches during the frame, CPU ms (ticket 42) */
            double up = 0;
            for (size_t k = 0; k < b->up_t0.n; k++) {
                double lo = b->up_t0.v[k] > t->begin ? b->up_t0.v[k] : t->begin;
                double hi = b->up_t1.v[k] < t->swap ? b->up_t1.v[k] : t->swap;
                up += hi > lo ? hi - lo : 0;
            }
            fprintf(tf, " upcpu=%.2f", up);
        }
        if (b->pres_on && i < b->pres_n) { /* tickets 42, 43 */
            const bs_bench_present *r = &b->pres[i];
            fprintf(tf, " run=%ld present=%s present_ms=%.2f msc=%llu flags=0x%x", r->run,
                    r->state == BS_BENCH_PRESENT_SHOWN       ? "P"
                    : r->state == BS_BENCH_PRESENT_DISCARDED ? "D"
                                                             : "-",
                    r->time_ms, r->msc, r->flags);
        }
        fprintf(tf, "\n");
    }
    bs_osfile_replace_commit(&trace, false);
}

bool bs_bench_finish(bs_bench *b, const char *backend, const char *gl_renderer, int fb_w, int fb_h)
{
    return bs_bench_finish_to(b, backend, gl_renderer, fb_w, fb_h, stdout);
}

/* Three steps (ticket 93): fill the results, judge them into bars, write
 * the text and the JSON from them (bench_report.c). */
bool bs_bench_finish_to(bs_bench *b, const char *backend, const char *gl_renderer, int fb_w, int fb_h, FILE *out)
{
    /* Where the script was, before the phase is closed (ticket 80). */
    if (!b->complete)
        bs_bench_stopped_note(b->stop_note, sizeof b->stop_note, b->cur >= 0 ? defs[b->cur].name : NULL,
                              b->last_phase >= 0 ? defs[b->last_phase].name : NULL, b->next, b->nsteps,
                              b->stop_why);
    set_phase(b, -1, bs_mono_ms());
    if (b->timer_queries)
        poll_queries(b);
    bs_bench_results *r = bs_xcalloc(1, sizeof *r);
    fill_results(b, r, backend, gl_renderer, fb_w, fb_h);
    bs_bench_report_judge(r);
    bs_bench_report_text(r, out);
    if (b->trace_path)
        write_trace(b);
    bs_osfile_replace json;
    bool written = false;
    if (bs_osfile_replace_begin(&json, b->json_path, 0666) == 0) {
        bs_bench_report_json(r, json.file);
        written = bs_osfile_replace_commit(&json, false) == 0;
    }
    if (written)
        fprintf(out, "JSON written to %s\n", b->json_path);
    else /* ticket 81: an older JSON there may say "pass" */
        fprintf(out, "couldn't write %s: the run fails (BIGSCREEN_BENCH_JSON says where it goes)\n", b->json_path);
    bool pass = bs_bench_run_passes(bs_bench_report_held(r), b->complete, b->gave_up, written);
    free(r);
    return pass;
}

/* ---- For tests (bench_testing.h) ------------------------------------------- */

/* n made-up samples between lo and lo + span, in a scrambled order. */
static void fixture_fill(dv *d, size_t n, double lo, double span)
{
    for (size_t i = 0; i < n; i++)
        dv_push(d, lo + span * (double)((i * 37 + 11) % 101) / 100.0);
}

static void fixture_frames(phase *p, double t0, double secs, long frames, double period, double late_every)
{
    p->ran = true;
    p->t0 = t0;
    p->t1 = t0 + secs * 1000.0;
    p->cpu0_ms = 1000.0 + t0 / 10.0;
    p->cpu1_ms = p->cpu0_ms + secs * 37.3;
    p->gpu0_ms = 500.0;
    p->gpu1_ms = 500.0 + (double)frames * 2.17;
    p->frames = frames;
    p->sw_all = frames * 3 + 7;
    p->sw_main = frames + 3;
    p->wakes = frames / 9 + 1;
    p->wake_max_ms = 1.37;
    p->sleeps = frames / 17 + 2;
    long iv = frames > 1 ? frames - 1 : 0;
    dv ivs = {0};
    fixture_fill(&ivs, (size_t)iv, period * 0.93, period * 0.19);
    if (late_every > 0 && iv > 0)
        for (long k = 0; k < iv; k += (long)late_every)
            ivs.v[k] = period * 2.11; /* a late frame now and then */
    /* Every fifth interval is a run's second frame (not counted for the
     * frame rate, with the frame callback); the rest come later in a run. */
    for (size_t k = 0; k < ivs.n; k++)
        bs_bench_frames_add(&p->fr, period, ivs.v[k], k % 5 == 0 ? 2 : 5, true);
    free(ivs.v);
    fixture_fill(&p->cb_int, (size_t)(iv / 2), period * 0.97, period * 0.07);
    p->cb_slots = (long)p->cb_int.n;
    fixture_fill(&p->cpu, (size_t)frames, 1.21, 3.43);
    fixture_fill(&p->gpu, (size_t)frames, 0.83, 2.71);
    fixture_fill(&p->tot, (size_t)frames, 2.13, 5.29);
    fixture_fill(&p->lat, (size_t)(frames / 4), 9.7, 13.1);
    fixture_fill(&p->mhz, (size_t)frames, 351.0, 517.0);
    p->cards_shown = (size_t)frames / 3;
    p->cards_bare = (size_t)frames / 11;
    p->card_frames_bare = (size_t)frames / 7;
    fixture_fill(&p->art_lat, p->cards_bare, 23.3, 171.7);
    p->upload_max_ms = 1.93;
    p->upload_max_any_ms = 4.17;
    p->return_storage_ms = -1;
}

bs_bench *bs_bench_fixture(const char *json_path)
{
    bs_bench *b = bs_xcalloc(1, sizeof *b);
    b->owns = true;
    b->pacing = "from the frame callback";
    b->pacing_json = "frame_callback";
    b->hz = 59.94;
    b->period_ms = 1000.0 / b->hz;
    b->json_path = bs_xstrdup(json_path);
    b->timer_queries = true;
    b->no_gl = true;
    b->cur = -1;
    b->last_phase = P_HIDDEN;
    b->skip_until = -1;
    b->guarded_hold = -1;
    b->last_q = -1;
    b->main_tid = 4242;
    b->base = 0;
    b->complete = true;
    b->writes_known = true;
    b->writes0 = b->writes1 = 5;
    b->base_from = "in-process";
    b->base_pause_ms = 3512.3;
    b->cold_ms = 812.7;
    b->cold_hidden_ms = 41.3;
    b->gpu_max_mhz = 1150;
    b->clock_source = "sysfs";
    bs_bench_split_init(&b->base_split, 3.0);
    bs_bench_split_add(&b->base_split, "kwin_way:gdrv0", false, 31);
    bs_bench_split_add(&b->base_split, "llvmpipe-0", false, 2);
    b->drv_base = bs_bench_split_driver(&b->base_split);
    b->capacity = true;
    b->clocks = (bs_bench_gpu_clocks){.known = true, .driver = "i915", .min_mhz = 1150, .max_mhz = 1150,
                                      .floor_mhz = 350, .top_mhz = 1150,
                                      .min_path = "/sys/class/drm/card1/gt_min_freq_mhz",
                                      .max_path = "/sys/class/drm/card1/gt_max_freq_mhz"};
    double per = b->period_ms;

    fixture_frames(&b->ph[P_LOAD], 0, 9.3, 83, per, 0);
    fixture_frames(&b->ph[P_IDLE], 9300, 10.0, 0, per, 0);
    phase *idle = &b->ph[P_IDLE];
    idle->switches_known = true;
    bs_bench_split_init(&idle->split, 10.0);
    bs_bench_split_add(&idle->split, "bigscreen", true, 3);
    bs_bench_split_add(&idle->split, "kwin_way:gdrv0", false, 97);
    bs_bench_split_add(&idle->split, "kwin_way:sh0", false, 4);
    bs_bench_split_add_compositor(&idle->split, 14);
    idle->top[0] = (thread_wakes){.tid = 5001, .n = 97, .who = {.name = "kwin_way:gdrv0", .origin = "kwin_way:gdrv0"}};
    idle->top[1] = (thread_wakes){.tid = 5002, .n = 14,
                                  .who = {.name = "wl_cursor_surfa", .origin = "wl_cursor_surfa", .compositor = true}};
    idle->top[2] = (thread_wakes){.tid = 4242, .n = 3, .who = {.name = "bigscreen", .origin = "bigscreen", .ours = true}};
    idle->top_n = 3;
    idle->cpu1_ms = idle->cpu0_ms + 41.7;
    fixture_frames(&b->ph[P_HOME_SCROLL], 19300, 7.9, 431, per, 97);
    fixture_frames(&b->ph[P_HOME_FANART], 27200, 10.6, 389, per, 0);
    b->ph[P_HOME_FANART].fs_frames = b->ph[P_HOME_FANART].frames; /* fullscreen */
    fixture_frames(&b->ph[P_MOVIES_GRID], 40300, 17.4, 1003, per, 211);
    fixture_frames(&b->ph[P_FAST_SCROLL], 60200, 26.1, 1489, per, 0);
    fixture_frames(&b->ph[P_PAGES], 86300, 19.5, 613, per, 0);
    fixture_frames(&b->ph[P_RETURN], 105800, 31.5, 1121, per, 0);
    phase *ret = &b->ph[P_RETURN];
    ret->returns = 3;
    ret->return_frames = 180;
    ret->return_makes = 0;
    ret->return_make_max_ms = 0;
    ret->return_frame_max_ms = 0.71;
    ret->return_storage_ms = 2.33;
    for (int k = 0; k < 180; k++)
        bs_bench_back_add(&ret->back, k % 60 == 0 ? -1 : k == 97 ? per * 2.07 : per * 1.01, per, k % 60 + 1, b->owns);
    fixture_frames(&b->ph[P_HIDDEN], 137300, 5.8, 0, per, 0);

    /* Presentation feedback for the first frames of home-scroll and pages. */
    b->pres_on = true;
    b->pres_cap = 64;
    b->pres = bs_xcalloc(b->pres_cap, sizeof *b->pres);
    for (int k = 0; k < 40; k++) {
        bs_bench_present *r = &b->pres[b->pres_n++];
        int ph = k < 24 ? P_HOME_SCROLL : P_PAGES;
        *r = (bs_bench_present){.phase = ph, .run = k < 24 ? k + 1 : k - 23, .swap_ms = 19300 + k * per,
                                .gpu_ms = 1.3 + 0.01 * k, .refresh_ms = per,
                                .state = k % 9 == 4 ? BS_BENCH_PRESENT_DISCARDED : BS_BENCH_PRESENT_SHOWN,
                                .msc = 1000 + (unsigned long long)k + (k > 30), .flags = BS_BENCH_PRESENT_VSYNC |
                                (k % 3 ? BS_BENCH_PRESENT_ZERO_COPY : 0u)};
        r->time_ms = r->state == BS_BENCH_PRESENT_SHOWN ? r->swap_ms + 7.3 + 0.37 * (double)(k % 7) : -1;
    }
    return b;
}

bs_bench *bs_bench_hooks_fixture(void)
{
    bs_bench *b = bs_xcalloc(1, sizeof *b);
    b->hz = 60;
    b->period_ms = 1000.0 / b->hz;
    b->timer_queries = true;
    b->no_gl = true;
    b->cur = -1;
    b->last_phase = -1;
    b->art_wait_from = -1;
    b->last_q = -1;
    b->cold_ms = 0; /* Home was seen: the swap hook reads no model */
    b->trace_path = bs_xstrdup("unused"); /* rows kept; written only by bs_bench_finish */
    b->pres_on = true;
    b->t_create = bs_mono_ms();
    return b;
}

void bs_bench_fake_queries(bs_bench *b, bool (*result)(void *ctx, long frame, double *ms), void *ctx)
{
    b->fake_q = result;
    b->fake_ctx = ctx;
}

size_t bs_bench_rows(const bs_bench *b) { return b->trace_n; }

double bs_bench_row_gpu(const bs_bench *b, size_t frame) { return frame < b->trace_n ? b->trace[frame].gpu : NAN; }

const bs_bench_present *bs_bench_presents(const bs_bench *b, size_t *n)
{
    *n = b->pres_n;
    return b->pres;
}
