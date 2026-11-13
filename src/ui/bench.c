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
#include "ui/bench_os.h"
#include "ui/bench_player.h"
#include "ui/bench_rules.h"
#include "ui/bench_testing.h"
#include "ui/cold_start.h"
#include "ui/gfx.h"
#include "ui/mono.h"
#include "ui/pacer.h"
#include "ui/textures.h"

#define COLD_START_BAR_MS 1000.0
#define COLD_START_GIVE_UP_MS 30000.0
#define SETTLE_AFTER_HOME_MS 3000.0
#define QUIET_BEFORE_SCRIPT_MS 6500.0 /* the model must have held still this long (the rail collapses ~5 s in) */
#define QUIET_GIVE_UP_AFTER_HOME_MS 25000.0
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

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

/* Card art's wait over the cards that came on screen: those whose art
 * was ready count 0 ms (so fewer bare cards can't look like a slower
 * wait); bare ones that left before their art are left out. */
static double wait_all(const dv *lat, size_t shown, size_t bare, double p)
{
    size_t zeros = shown > bare ? shown - bare : 0;
    if (!zeros && !lat->n)
        return NAN;
    size_t n = zeros + lat->n, i = (size_t)ceil(p / 100.0 * (double)n);
    i = i ? i - 1 : 0;
    if (i < zeros)
        return 0;
    dv copy = {.v = bs_xcalloc(lat->n ? lat->n : 1, sizeof(double)), .n = lat->n, .cap = lat->n};
    memcpy(copy.v, lat->v, lat->n * sizeof(double));
    qsort(copy.v, copy.n, sizeof *copy.v, cmp_d);
    double v = copy.v[i - zeros];
    free(copy.v);
    return v;
}

/* Percentile by nearest rank; sorts in place. NAN when empty. */
static double pct(dv *d, double p)
{
    if (!d->n)
        return NAN;
    qsort(d->v, d->n, sizeof *d->v, cmp_d);
    size_t i = (size_t)ceil(p / 100.0 * (double)d->n);
    return d->v[i ? i - 1 : 0];
}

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
    dv sw_int, cb_int, cpu, gpu, tot, lat;
    dv layer[BS_GFX_LAYER_COUNT]; /* GPU ms per frame by layer (BIGSCREEN_BENCH_LAYERS) */
    dv mhz; /* the GPU's clock per frame, sampled at its swap (ticket 42) */
    long frames, late_frames, slots, missed, cb_slots, cont_n, wakes;
    long sleeps; /* the loop went to sleep (and so woke again) */
    thread_wakes top[TOP_THREADS]; /* idle phases: the threads that switched most */
    int top_n;
    bool switches_known;  /* the OS gave both snapshots */
    bs_bench_split split; /* idle phases: ours against the driver's/the OS's (bench_rules.h) */
    double cont_ms; /* sum of the back-to-back swap intervals the frame rate bar counts (bench_rules.h) */
    double all_ms;  /* sum of every back-to-back swap interval */
    long all_n;
    char fps_note[96];
    long fs_frames;      /* of `frames`, drawn while the window was fullscreen (ticket 60) */
    char cost_note[160]; /* fullscreen: the c+g95's GPU clock (information) */
    char cap_note[160];  /* BIGSCREEN_BENCH_CAPACITY: the pinned clock's verdict */
    double wake_max_ms;
    double grace_ms; /* frames this far into the phase are not yet counted as "late" */
    /* Art (textures.h's counts): at the start, then the phase's own. */
    bs_textures_counts art0;
    size_t cards_shown, cards_bare, card_frames_bare;
    double upload_max_ms, upload_max_any_ms;
    dv art_lat; /* card art, ms from on screen to ready */
    size_t io0, io1; /* art_io marks (ticket 37): the art loads finished in the phase */
    /* Ticket 39: the first frames after the playback screen went. */
    size_t returns, return_frames, return_makes;
    double return_make_max_ms, return_frame_max_ms, return_storage_ms;
    bs_bench_back back; /* ticket 84: those frames' intervals, on their own */
    char back_note[96];
} phase;

/* S_ACT: an Action tapped; S_HELD_*: one held (ticket 85: never keys).
 * S_CHECK: the model as `arg` (a bs_bench_expect) says, or the run stops.
 * S_TO_COLUMN0: Lefts to the grid row's first column. S_RETURN_END: the
 * return phase's steps end (where a skipped return phase resumes). */
typedef enum step_kind {
    S_PHASE,
    S_ACT,
    S_HELD_DOWN,
    S_HELD_UP,
    S_CHECK,
    S_TO_COLUMN0,
    S_RETURN_END,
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
    char guard_what[160], guard_note[96], cursor_note[48];
    char modules_note[512];
    double cold_ms, cold_abs;
    bool gave_up;
    uint64_t seen_rev;
    double rev_changed_at;
    bool timer_queries;
    bool no_gl; /* bs_bench_fixture: no GL objects were made */
    bool layers; /* BIGSCREEN_BENCH_LAYERS: per-layer GPU timestamps */
    int ncols;   /* layers reported: the coarse ones, or all with BIGSCREEN_BENCH_LAYERS=2 */
    dv up_t0, up_t1; /* the upload thread's batches (CPU, ms since t_create), for the trace */
    unsigned long long up_k;
    double gpu_max_mhz; /* bs_bench_os_gpu_mhz's top clock, -1 unknown */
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
    bool skipping;       /* Play showed a message: the return phase's steps are skipped */
    bool return_skipped; /* ... and so are its bars */
    bool writes_known;   /* the Household's state writes were read when the script started */
    uint64_t writes0, writes1; /* bs_core_household_writes then, and at the last poll */
    bs_textures *tex; /* the art cache, for the per-phase art counts; NULL until the renderer exists */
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

    /* Home: along the first row (taps, then a long hold so the repeat runs). */
    expect(b, t, BS_BENCH_EXPECT_HOME, "before home-scroll");
    add_step(b, t, S_PHASE, NULL, P_HOME_SCROLL);
    for (int i = 0; i < 6; i++, t += 300)
        tap(b, t, BS_ACTION_RIGHT);
    t += 400;
    hold(b, t, BS_ACTION_RIGHT, 2600 * k);
    t += 2600 * k + 600;
    hold(b, t, BS_ACTION_LEFT, 1600 * k);
    t += 1600 * k + 600;

    /* Home: focus moves that change the backdrop (a fanart cross-fade each). */
    expect(b, t, BS_BENCH_EXPECT_HOME, "before home-fanart");
    add_step(b, t, S_PHASE, NULL, P_HOME_FANART);
    static const bs_action fan[] = {BS_ACTION_DOWN, BS_ACTION_RIGHT, BS_ACTION_RIGHT, BS_ACTION_UP,
                                    BS_ACTION_RIGHT, BS_ACTION_DOWN,  BS_ACTION_LEFT,  BS_ACTION_DOWN,
                                    BS_ACTION_LEFT,  BS_ACTION_UP,    BS_ACTION_UP};
    for (size_t i = 0; i < sizeof fan / sizeof fan[0]; i++, t += 900)
        tap(b, t, fan[i]);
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
    hold(b, t, BS_ACTION_DOWN, 5000 * k);
    t += 5000 * k + 700;
    hold(b, t, BS_ACTION_UP, 3000 * k);
    t += 3000 * k + 700;
    for (int i = 0; i < 5; i++, t += 300)
        tap(b, t, BS_ACTION_PAGE_DOWN);
    t += 500;
    hold(b, t, BS_ACTION_RIGHT, 2500 * k);
    t += 2500 * k + 700;
    tap(b, t, BS_ACTION_LAST);
    t += 1500;
    tap(b, t, BS_ACTION_FIRST);
    t += 1500;

    /* Fast scroll (ticket 31). The grid must be sorted A-Z (the default;
     * the bench refuses to start otherwise, ticket 85). Unmeasured: Right
     * onto the letter strip (where the hold Right above ends), up to '#'
     * and Select, back to the top. Then Down held through the whole grid at
     * the key repeat (16 rows a second after 2 s; 12 s reaches about 170
     * rows), then twice: Right to the strip, 8 letters up, Select to jump. */
    add_step(b, t, S_PHASE, NULL, -1);
    for (int i = 0; i < 8; i++, t += 80)
        tap(b, t, BS_ACTION_RIGHT);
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

    /* Unmeasured: back to the row's first column, so the six Rights below
     * stay in the row (a Right from its last column would enter the strip,
     * and the next Select would jump instead of opening a Movie). */
    add_step(b, t, S_PHASE, NULL, -1);
    expect(b, t, BS_BENCH_EXPECT_GRID, "after the letter jumps");
    add_step(b, t, S_TO_COLUMN0, "to the row's first column", 0);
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
        b->skipping = true;
        return true;
    }
    return stop_at(b, s, bs_bench_expect_name(e), saw);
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
    case S_HELD_UP:
        bs_core_on_held_action(core, "bench", (bs_action)s->arg, false);
        break;
    case S_CHECK:
        return run_check(b, core, s);
    case S_TO_COLUMN0: {
        const bs_screen_model *m = bs_core_model(core);
        const bs_model_section *g = m->focus.section >= 0 && (size_t)m->focus.section < m->section_count
                                        ? &m->sections[m->focus.section]
                                        : NULL;
        int lefts = g && g->kind == BS_SECTION_GRID && g->columns > 0 && m->focus.item > 0
                        ? m->focus.item % g->columns
                        : 0;
        for (int i = 0; i < lefts; i++) {
            bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_LEFT, .phase = BS_ACTION_PRESS});
            bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_LEFT, .phase = BS_ACTION_RELEASE});
        }
        break;
    }
    case S_RETURN_END:
        b->skipping = false;
        break;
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
        if (b->cold_ms >= 0 && settled) {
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
    bool go = true;
    while (go && b->next < b->nsteps && now >= b->base + b->steps[b->next].at) {
        const step *s = &b->steps[b->next++];
        /* Play showed a message: the rest of the return phase isn't run. */
        if (b->skipping && s->kind != S_RETURN_END)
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
    const char *e = getenv("BIGSCREEN_BENCH_DRIVER_BASELINE");
    if (e && e[0]) {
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
    b->adapter_join = b->adapter_done = -1;
    b->pending_input = -1;
    b->last_q = -1;
    const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
    b->hz = dm && dm->refresh_rate > 1 ? dm->refresh_rate : 60.0;
    b->period_ms = 1000.0 / b->hz;
    const char *e = getenv("BIGSCREEN_BENCH_SHORT");
    b->short_run = e && e[0] && strcmp(e, "0") != 0;
    e = getenv("BIGSCREEN_BENCH_STANDBY_S");
    b->standby_s = e ? atoi(e) : 0;
    e = getenv("BIGSCREEN_BENCH_DPMS");
    b->dpms = e && e[0] && strcmp(e, "0") != 0;
    e = getenv("BIGSCREEN_BENCH_STANDBY_GRACE_S");
    b->standby_grace_s = e && e[0] ? atof(e) : (b->dpms ? HIDE_GRACE_MS / 1000.0 : 15.0);
    e = getenv("BIGSCREEN_BENCH_JSON");
    b->json_path = bs_xstrdup(e && e[0] ? e : "bigscreen-bench.json");

    b->timer_queries = epoxy_gl_version() >= 33 || epoxy_has_gl_extension("GL_ARB_timer_query");
    if (b->timer_queries)
        for (int i = 0; i < QRING; i++)
            glGenQueries(1, &b->q[i].id);
    e = getenv("BIGSCREEN_BENCH_LAYERS");
    b->layers = b->timer_queries && e && e[0] && strcmp(e, "0") != 0;
    if (b->layers) {
        int level = atoi(e) >= 2 ? 2 : 1;
        bs_gfx_prof_enable(level);
        b->ncols = level >= 2 ? BS_GFX_LAYER_COUNT : BS_GFX_LAYER_COARSE;
    }
    e = getenv("BIGSCREEN_BENCH_TRACE");
    if (e && e[0])
        b->trace_path = bs_xstrdup(e);
    e = getenv("BIGSCREEN_BENCH_CAPACITY");
    b->capacity = e && e[0] && strcmp(e, "0") != 0;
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
        free(b->ph[i].sw_int.v);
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
        GLint ready = 0;
        glGetQueryObjectiv(s->id, GL_QUERY_RESULT_AVAILABLE, &ready);
        if (!ready)
            continue;
        GLuint64 ns = 0;
        glGetQueryObjectui64v(s->id, GL_QUERY_RESULT, &ns);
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

    if (b->timer_queries)
        poll_queries(b);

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
        b->burst = continuous ? b->burst + 1 : 1;
        /* Missed vsyncs: swap to swap between frames that followed straight
         * on from each other. Every frame waits for the previous one's frame
         * callback, so 1.5 periods or more means a callback was missed. */
        if (continuous) {
            double d = now - b->last_swap;
            dv_push(&p->sw_int, d);
            double slots = floor(d / b->period_ms + 0.5);
            if (slots < 1)
                slots = 1;
            p->slots += (long)slots;
            if (d > 1.5 * b->period_ms)
                p->missed += (long)slots - 1;
            p->all_ms += d;
            p->all_n++;
            if (bs_bench_fps_counts(b->owns, b->burst)) {
                p->cont_ms += d;
                p->cont_n++;
            }
        }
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
                bs_bench_back_add(&p->back, continuous ? now - b->last_swap : -1, b->period_ms);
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
                                             .interval = b->have_prev && !b->slept ? now - b->last_swap : -1, .w0 = b->w0 - b->t_create, .w1 = b->w1 - b->t_create,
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

/* ---- Report ------------------------------------------------------------- */

typedef enum verdict { V_PASS, V_FAIL, V_SKIP, V_INFO } verdict; /* info: reported, not judged */
typedef struct bar {
    const char *phase;
    const char *what;
    double value, limit;
    const char *unit;
    verdict v;
    const char *note;
} bar;

#define MAX_BARS 96

static double secs(const phase *p) { return (p->t1 - p->t0) / 1000.0; }

static void add_bar(bar *bars, int *n, const char *pname, const char *what, double value, double limit,
                    const char *unit, verdict v, const char *note)
{
    if (*n < MAX_BARS)
        bars[(*n)++] = (bar){pname, what, value, limit, unit, v, note};
}

/* A JSON string: quotes, backslashes and control characters escaped
 * (bench_rules.h). */
static void json_str(FILE *f, const char *s)
{
    char small[256];
    size_t need = bs_bench_json_escape(s, small, sizeof small);
    if (need < sizeof small) {
        fputs(small, f);
        return;
    }
    char *big = bs_xmalloc(need + 1);
    bs_bench_json_escape(s, big, need + 1);
    fputs(big, f);
    free(big);
}

static void json_num(FILE *f, const char *key, double v, bool last)
{
    if (isnan(v))
        fprintf(f, "\"%s\": null%s", key, last ? "" : ", ");
    else
        fprintf(f, "\"%s\": %.3f%s", key, v, last ? "" : ", ");
}

/* "nvoglv64.dll 10.02/s (1 thread, 1 at >= 1/s); ntdll.dll 0.03/s (2 threads)" */
static void modules_text(const bs_bench_split *s, char *out, size_t size)
{
    size_t used = 0;
    out[0] = '\0';
    for (int m = 0; m < s->module_n && used < size; m++) {
        const bs_bench_module *mod = &s->modules[m];
        int w = snprintf(out + used, size - used, "%s%s %.2f/s (%d thread%s", m ? "; " : "", mod->name,
                         s->secs > 0 ? (double)mod->n / s->secs : 0, mod->threads, mod->threads == 1 ? "" : "s");
        if (w > 0 && (size_t)w < size - used && mod->active)
            w += snprintf(out + used + (size_t)w, size - used - (size_t)w, ", %d at >= %.0f/s", mod->active,
                          BS_BENCH_DRIVER_ACTIVE_PER_S);
        if (w > 0 && (size_t)w < size - used)
            w += snprintf(out + used + (size_t)w, size - used - (size_t)w, ")");
        used += w > 0 ? (size_t)w : 0;
    }
    if (!s->module_n)
        snprintf(out, size, "none");
}

static void json_modules(FILE *f, const bs_bench_split *s)
{
    fprintf(f, "[");
    for (int m = 0; m < s->module_n; m++) {
        const bs_bench_module *mod = &s->modules[m];
        fprintf(f, "%s{\"module\": ", m ? ", " : "");
        json_str(f, mod->name);
        fprintf(f, ", \"threads\": %d, \"active_threads\": %d, \"ctx_switches\": %ld, ", mod->threads, mod->active,
                mod->n);
        json_num(f, "per_s", s->secs > 0 ? (double)mod->n / s->secs : NAN, true);
        fprintf(f, "}");
    }
    fprintf(f, "]");
}

/* The art store (ticket 37b): which one served, its first open (where
 * Defender scans it), its first queries and the one-off import; null where
 * there was none (the files). */
static void json_art_store(FILE *f)
{
    bs_art_store_stats st;
    if (!bs_art_store_read_current(&st))
        st = (bs_art_store_stats){.open_ms = -1, .index_ms = -1, .import_ms = -1};
    fprintf(f, "  \"art_store\": \"%s\", \"art_store_asked\": \"%s\", ", bs_art_store_names[st.kind],
            bs_art_store_names[st.asked]);
    json_num(f, "store_open_ms", st.open_ms < 0 ? NAN : st.open_ms, false);
    json_num(f, "store_index_ms", st.index_ms < 0 ? NAN : st.index_ms, false);
    json_num(f, "import_ms", st.import_ms < 0 ? NAN : st.import_ms, false);
    fprintf(f, "\"import_done\": %s, \"store_imported\": %zu, \"store_hits\": %zu, \"store_misses\": %zu, "
               "\"store_fell_back\": %s,\n",
            st.import_done ? "true" : "false", st.imported, st.hits, st.misses, st.fell_back ? "true" : "false");
}

/* Art I/O timing (ticket 37): per kind and stage, count and ms. */
static void json_art_io(FILE *f, const bs_art_io_summary *s)
{
    fprintf(f, "{\"files\": %zu, ", s->files[BS_ART_IO_KINDS]);
    json_num(f, "total_ms", s->total_ms, false);
    json_num(f, "open_read_ms", s->open_read_ms, false);
    json_num(f, "open_read_pct", 100.0 * s->open_read_share, false);
    json_num(f, "file_io_ms", s->file_io_ms, false);
    json_num(f, "file_io_pct", 100.0 * s->file_io_share, false);
    fprintf(f, "\"dropped\": %zu, \"kinds\": {", s->dropped);
    bool first = true;
    for (int k = 0; k <= BS_ART_IO_KINDS; k++) {
        if (!s->files[k])
            continue;
        fprintf(f, "%s\"%s\": {\"files\": %zu", first ? "" : ", ",
                k < BS_ART_IO_KINDS ? bs_art_io_kind_names[k] : "all", s->files[k]);
        first = false;
        for (int st = 0; st < BS_ART_IO_STAGES; st++) {
            const bs_art_io_cell *c = &s->cell[k][st];
            if (!c->n)
                continue;
            fprintf(f, ", \"%s\": {\"n\": %zu, ", bs_art_io_stage_names[st], c->n);
            json_num(f, "p50_ms", c->p50_ms, false);
            json_num(f, "p95_ms", c->p95_ms, false);
            json_num(f, "max_ms", c->max_ms, false);
            json_num(f, "total_ms", c->total_ms, true);
            fprintf(f, "}");
        }
        fprintf(f, "}");
    }
    fprintf(f, "}}");
}

/* The idle phase's bar on bigscreen's own threads, the driver/OS threads
 * beside it (info), and the guard against the driver baseline. */
static void idle_wakeup_bars(bs_bench *b, const phase *p, const char *pname, bar *bars, int *nb)
{
    double own = p->switches_known ? bs_bench_split_ours_per_s(&p->split) : NAN;
    add_bar(bars, nb, pname, bs_bench_os_wakeup_bar, own, BS_BENCH_IDLE_WAKE_BAR_PER_S, "/s",
            p->switches_known && own < BS_BENCH_IDLE_WAKE_BAR_PER_S ? V_PASS : V_FAIL,
            p->switches_known ? NULL : "the OS wouldn't list the threads");
    if (p->switches_known) {
        modules_text(&p->split, b->modules_note, sizeof b->modules_note);
        add_bar(bars, nb, pname, "driver/OS threads by module (reported, not judged)", NAN, NAN, "", V_INFO,
                b->modules_note);
        snprintf(b->cursor_note, sizeof b->cursor_note, "%.2f/s",
                 bs_bench_split_compositor_per_s(&p->split));
        add_bar(bars, nb, pname, "SDL's Wayland cursor thread, compositor-driven (reported, not judged)", NAN, NAN,
                "", V_INFO, b->cursor_note);
    }
    bs_bench_driver idle = p->switches_known ? bs_bench_split_driver(&p->split) : (bs_bench_driver){0};
    bs_bench_guard g = bs_bench_driver_guard(idle, b->base_from ? b->drv_base : (bs_bench_driver){0});
    if (g == BS_BENCH_GUARD_UNKNOWN) {
        snprintf(b->guard_what, sizeof b->guard_what, "driver threads vs baseline: %s",
                 b->base_from ? "no idle reading" : "baseline unknown");
        add_bar(bars, nb, pname, b->guard_what, NAN, NAN, "/s", V_SKIP,
                b->base_from ? "the OS wouldn't list the threads"
                             : "set BIGSCREEN_BENCH_DRIVER_BASELINE=\"threads=<n>,rate=<per s>\"");
        return;
    }
    snprintf(b->guard_what, sizeof b->guard_what, "driver threads vs baseline: %d vs %d, rate %.2f vs %.2f/s",
             idle.threads, b->drv_base.threads, idle.rate, b->drv_base.rate);
    if (g == BS_BENCH_GUARD_MORE_THREADS)
        snprintf(b->guard_note, sizeof b->guard_note, "more driver/OS threads waking >= %.0f/s than the baseline",
                 BS_BENCH_DRIVER_ACTIVE_PER_S);
    else
        snprintf(b->guard_note, sizeof b->guard_note, "driver/OS rate over baseline x %.2f + %.1f/s",
                 BS_BENCH_DRIVER_RATE_FACTOR, BS_BENCH_DRIVER_RATE_SLACK_PER_S);
    add_bar(bars, nb, pname, b->guard_what, idle.rate, bs_bench_driver_rate_limit(b->drv_base.rate), "/s",
            g == BS_BENCH_GUARD_PASS ? V_PASS : V_FAIL, g == BS_BENCH_GUARD_PASS ? NULL : b->guard_note);
}

/* BIGSCREEN_BENCH_CAPACITY (ticket 60): with the GPU clock pinned, an
 * animating phase's CPU+GPU p95 is its cost at that clock, reported (not
 * judged) against half the budget, and whether the clock held. */
static void capacity_bar(bs_bench *b, phase *p, const char *pname, bs_bench_frame_verdict fv, bar *bars, int *nb)
{
    bs_bench_pin pin = bs_bench_clock_pin(&b->clocks);
    if (!b->capacity || !fv.cost_has_gpu || (pin != BS_BENCH_PIN_TOP && pin != BS_BENCH_PIN_BELOW))
        return;
    const char *below = pin == BS_BENCH_PIN_BELOW ? "; pinned below the top" : "";
    if (p->mhz.n) {
        double p50 = pct(&p->mhz, 50);
        snprintf(p->cap_note, sizeof p->cap_note, "%s half the budget; the clock %s (p50 %.0f MHz)%s",
                 fv.cost_ok ? "within" : "over",
                 bs_bench_clock_held(p50, b->clocks.min_mhz) ? "held" : "did NOT hold", p50, below);
    } else {
        snprintf(p->cap_note, sizeof p->cap_note, "%s half the budget; the clock wasn't sampled%s",
                 fv.cost_ok ? "within" : "over", below);
    }
    static char what[96]; /* the same for every phase */
    snprintf(what, sizeof what, "capacity: frame CPU+GPU p95 at a pinned %.0f MHz", b->clocks.min_mhz);
    add_bar(bars, nb, pname, what, fv.cost_ms, b->period_ms / 2, "ms", V_INFO, p->cap_note);
}

/* The capacity diagnostic's section of the report: the pin, or how to pin. */
static void capacity_report(const bs_bench *b, FILE *jf, FILE *out)
{
    if (!b->capacity)
        return;
    const bs_bench_gpu_clocks *c = &b->clocks;
    bs_bench_pin pin = bs_bench_clock_pin(c);
    fprintf(out, "\ncapacity diagnostic (BIGSCREEN_BENCH_CAPACITY; ticket 60): ");
    if (pin == BS_BENCH_PIN_UNKNOWN) {
        fprintf(out, "the GPU's clock isn't readable here, so no capacity number.\n%s", bs_bench_os_gpu_clock_hint);
    } else if (pin == BS_BENCH_PIN_NONE) {
        char cmds[1024];
        bs_bench_pin_commands(c, cmds, sizeof cmds);
        fprintf(out, "the clock is the governor's (%s, limits %.0f-%.0f MHz, hardware %.0f-%.0f), so the c+g95 above is\n"
               "at the clocks the GPU clock lines show, not a capacity number. Only root can pin it: to measure at\n"
               "full clock, run these, run the bench again with BIGSCREEN_BENCH_CAPACITY=1, then undo:\n%s",
               c->driver, c->min_mhz, c->max_mhz, c->floor_mhz, c->top_mhz, cmds);
    } else {
        char cmds[1024];
        bs_bench_pin_commands(c, cmds, sizeof cmds);
        const char *undo = strstr(cmds, "# undo");
        fprintf(out, "the clock is pinned at %.0f MHz (%s; the top is %.0f): each animating phase's \"capacity\" line in\n"
               "the bars is its CPU+GPU p95 at that clock. Undo the pin when done:\n%s",
               c->min_mhz, c->driver, c->top_mhz, undo ? undo : "");
    }
    if (jf) {
        static const char *const names[] = {"unknown", "none", "top", "below_top"};
        fprintf(jf, "  \"capacity\": {\"pin\": \"%s\", \"driver\": ", names[pin]);
        if (c->driver)
            json_str(jf, c->driver);
        else
            fprintf(jf, "null");
        fprintf(jf, ", ");
        json_num(jf, "min_mhz", c->known ? c->min_mhz : NAN, false);
        json_num(jf, "max_mhz", c->known ? c->max_mhz : NAN, false);
        json_num(jf, "floor_mhz", c->known && c->floor_mhz > 0 ? c->floor_mhz : NAN, false);
        json_num(jf, "top_mhz", c->known ? c->top_mhz : NAN, true);
        fprintf(jf, "},\n");
    }
}

bool bs_bench_finish(bs_bench *b, const char *backend, const char *gl_renderer, int fb_w, int fb_h)
{
    return bs_bench_finish_to(b, backend, gl_renderer, fb_w, fb_h, stdout);
}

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
    bar bars[MAX_BARS];
    int nb = 0;
    double budget = b->period_ms;

    fprintf(out, "\nbigscreen --bench: %s, %dx%d at %.3f Hz (vsync budget %.2f ms, half %.2f ms)\n", backend, fb_w, fb_h,
           b->hz, budget, budget / 2);
    fprintf(out, "GL: %s; pacing: %s; timer queries: %s\n", gl_renderer, b->pacing,
           b->timer_queries ? "on" : "unavailable");
    {
        /* Ticket 60: which frame bar the animating phases get. */
        int fs_n = 0, win_n = 0;
        for (int i = 0; i < P_COUNT; i++)
            if (b->ph[i].ran && defs[i].animating)
                bs_bench_phase_mode(b->ph[i].frames, b->ph[i].fs_frames) == BS_BENCH_FULLSCREEN ? fs_n++ : win_n++;
        const char *fs_rule = "fullscreen: frames are judged by missed vsyncs (<= 1%) and the frame interval (p99 <= 1.5\n"
                              "refresh periods); the CPU+GPU p95 is information, beside the GPU clock it ran at (the\n"
                              "governor clocks an iGPU down when the compositor scans us out; ticket 60)";
        const char *win_rule = "windowed: today's bar, frame CPU+GPU p95 within half the vsync budget and missed vsyncs <= 1%";
        if (fs_n && !win_n)
            fprintf(out, "window %s\n", fs_rule);
        else if (win_n && !fs_n)
            fprintf(out, "window %s\n", win_rule);
        else if (fs_n)
            fprintf(out, "window: mixed, by phase (the bars say which). %s; %s\n", fs_rule, win_rule);
        fprintf(out, "\n");
    }
    fprintf(out, "%-12s %6s %6s | %7s %7s %6s | %6s %6s %6s %6s | %6s %6s | %5s %5s %6s %4s\n", "phase", "secs", "frames",
           "int p50", "int p99", "miss%", "cpu50", "cpu95", "gpu95", "c+g95", "lat50", "lat99", "cpu%", "sw/s",
           "mainsw", "late");
    bs_osfile_replace json;
    FILE *jf = bs_osfile_replace_begin(&json, b->json_path, 0666) == 0 ? json.file : NULL;
    if (jf) {
        fprintf(jf, "{\n  \"backend\": ");
        json_str(jf, backend ? backend : "");
        fprintf(jf, ", \"gl_renderer\": ");
        json_str(jf, gl_renderer ? gl_renderer : "");
        fprintf(jf, ", \"width\": %d, \"height\": %d,\n", fb_w, fb_h);
        fprintf(jf, "  \"refresh_hz\": %.3f, \"vsync_budget_ms\": %.3f, \"pacing\": \"%s\", \"timer_queries\": %s,\n",
                b->hz, budget, b->pacing_json, b->timer_queries ? "true" : "false");
        if (b->cold_ms < 0)
            fprintf(jf, "  \"cold_start_ms\": null,\n");
        else
            fprintf(jf, "  \"cold_start_ms\": %.1f, \"cold_start_beside_hidden_ms\": %.1f,\n", b->cold_ms,
                    b->cold_hidden_ms);
        /* Each stage's end, ms since the process started (cold_start.h). */
        fprintf(jf, "  \"cold_start_stages\": {");
        bool first = true;
        for (int s = 0; s < BS_COLD_COUNT; s++) {
            double ms = bs_cold_ms((bs_cold_stage)s);
            if (ms < 0)
                continue;
            fprintf(jf, "%s\"%s\": %.1f", first ? "" : ", ", bs_cold_name((bs_cold_stage)s), ms);
            first = false;
        }
        fprintf(jf, "},\n");
        json_art_store(jf);
        fprintf(jf, "  \"driver_baseline\": {\"source\": ");
        if (b->base_from)
            json_str(jf, b->base_from);
        else
            fprintf(jf, "null");
        fprintf(jf, ", \"pause_ms\": %.1f, ", b->base_pause_ms);
        json_num(jf, "seconds", b->base_from && b->base_split.secs > 0 ? b->base_split.secs : NAN, false);
        if (b->base_from)
            fprintf(jf, "\"threads\": %d, ", b->drv_base.threads);
        else
            fprintf(jf, "\"threads\": null, ");
        json_num(jf, "ctx_switches_per_s", b->base_from ? b->drv_base.rate : NAN, false);
        json_num(jf, "rate_limit_per_s", b->base_from ? bs_bench_driver_rate_limit(b->drv_base.rate) : NAN, false);
        fprintf(jf, "\"by_module\": ");
        json_modules(jf, &b->base_split);
        fprintf(jf, "},\n");
        fprintf(jf, "  \"driver_rate_factor\": %.2f, \"driver_rate_slack_per_s\": %.2f, "
                "\"driver_active_per_s\": %.2f,\n",
                BS_BENCH_DRIVER_RATE_FACTOR, BS_BENCH_DRIVER_RATE_SLACK_PER_S, BS_BENCH_DRIVER_ACTIVE_PER_S);
        fprintf(jf, "  \"phases\": [\n");
    }
    bool first_json = true;
    for (int i = 0; i < P_COUNT; i++) {
        phase *p = &b->ph[i];
        const phase_def *d = &defs[i];
        if (!p->ran) {
            /* Ticket 80: an animating phase every script has, never entered. */
            if (bs_bench_absent_phase_fails(d->animating))
                add_bar(bars, &nb, d->name, "the phase ran", NAN, NAN, "", V_FAIL, "it never started");
            continue;
        }
        double s = secs(p);
        dv *iv = &p->sw_int;
        double i50 = pct(iv, 50), i99 = pct(iv, 99);
        double c50 = pct(&p->cpu, 50), c95 = pct(&p->cpu, 95);
        double g95 = pct(&p->gpu, 95);
        double t95 = pct(&p->tot, 95);
        double l50 = pct(&p->lat, 50), l99 = pct(&p->lat, 99);
        double missed_pct = p->slots ? 100.0 * (double)p->missed / (double)p->slots : 0;
        double fps = p->cont_ms > 0 ? 1000.0 * (double)p->cont_n / p->cont_ms : 0;
        double fps_all = p->all_ms > 0 ? 1000.0 * (double)p->all_n / p->all_ms : 0;
        double cpu_pct = bs_bench_cpu_pct(p->cpu1_ms - p->cpu0_ms, p->t1 - p->t0);
        double sw_s = s > 0 ? (double)p->sw_all / s : 0;
        fprintf(out, "%-12s %6.1f %6ld | %7.2f %7.2f %6.2f | %6.2f %6.2f %6.2f %6.2f | %6.1f %6.1f | %5.1f %5.1f %6ld %4ld\n",
               d->name, s, p->frames, i50, i99, missed_pct, c50, c95, g95, t95, l50, l99, cpu_pct, sw_s, p->sw_main,
               p->late_frames);

        bs_bench_window_mode mode = bs_bench_phase_mode(p->frames, p->fs_frames);
        bool fs = mode == BS_BENCH_FULLSCREEN;
        int first_bar = nb;
        if (d->animating) {
            /* Ticket 60: windowed, the cost is the bar; fullscreen, frames on
             * time are, and the cost is shown beside its GPU clock. */
            bs_bench_frame_stats fst = {.period_ms = budget, .slots = p->slots, .missed = p->missed,
                                        .interval_p99_ms = i99,
                                        .cpu_gpu_p95_ms = b->timer_queries && p->tot.n ? t95 : NAN,
                                        .cpu_p95_ms = p->frames ? c95 : NAN};
            bs_bench_frame_verdict fv;
            bs_bench_frame_bars(mode, &fst, &fv);
            const char *cost_what = fv.cost_has_gpu ? (fs ? "frame CPU+GPU p95 (fullscreen: information)"
                                                          : "frame CPU+GPU p95 within half the vsync budget (windowed)")
                                                    : (fs ? "frame CPU p95, no GPU times (fullscreen: information)"
                                                          : "frame CPU p95 within half the vsync budget (windowed; no GPU times)");
            if (fs) {
                double mhz_mean = p->mhz.n ? mean(&p->mhz) : NAN, mhz_p50 = pct(&p->mhz, 50);
                if (p->mhz.n)
                    snprintf(p->cost_note, sizeof p->cost_note,
                             "%s half the budget at a GPU clock of %.0f/%.0f MHz mean/p50, top %.0f",
                             fv.cost_ok ? "within" : "over", mhz_mean, mhz_p50, b->gpu_max_mhz);
                else
                    snprintf(p->cost_note, sizeof p->cost_note, "%s half the budget; GPU clock unknown here",
                             fv.cost_ok ? "within" : "over");
            }
            add_bar(bars, &nb, d->name, cost_what, fv.cost_ms, budget / 2, "ms",
                    fs ? V_INFO : fv.cost_ok ? V_PASS : V_FAIL, fs ? p->cost_note : NULL);
            add_bar(bars, &nb, d->name, "missed vsyncs", fv.missed_pct, BS_BENCH_MISSED_BAR_PCT, "%",
                    fv.missed_ok ? V_PASS : V_FAIL, p->slots ? NULL : "no continuous frames were drawn");
            if (fv.interval_judged)
                add_bar(bars, &nb, d->name, "frame interval p99 within 1.5 refresh periods (fullscreen)", i99,
                        fv.interval_limit_ms, "ms", fv.interval_ok ? V_PASS : V_FAIL,
                        p->slots ? NULL : "no continuous frames were drawn");
            capacity_bar(b, p, d->name, fv, bars, &nb);
            if (b->owns)
                snprintf(p->fps_note, sizeof p->fps_note, "from each run's frame %d on; %.2f fps counting every interval",
                         BS_BENCH_FPS_RUN_START + 2, fps_all);
            add_bar(bars, &nb, d->name, "back-to-back frame rate within 2% of the display's", fps,
                    b->hz * 1.02, " fps", fps <= b->hz * 1.02 ? V_PASS : V_FAIL, b->owns ? p->fps_note : NULL);
        }
        if (d->idle) {
            add_bar(bars, &nb, d->name, "frames drawn", (double)p->frames, 0, "", p->frames == 0 ? V_PASS : V_FAIL,
                    NULL);
            idle_wakeup_bars(b, p, d->name, bars, &nb);
            /* Ticket 83: a thread that spins never blocks, so only the CPU shows it. */
            add_bar(bars, &nb, d->name, "process CPU, share of one core", cpu_pct, BS_BENCH_IDLE_CPU_BAR_PCT, "%",
                    bs_bench_idle_cpu_ok(cpu_pct) ? V_PASS : V_FAIL, NULL);
        }
        if (d->silent)
            add_bar(bars, &nb, d->name, "frames drawn after the grace period", (double)p->late_frames, 0, "",
                    p->late_frames == 0 ? V_PASS : V_FAIL, NULL);
        if (i == P_RETURN) { /* ticket 41: storage made on the frames back (loop uploads; the upload thread makes its own) */
            add_bar(bars, &nb, d->name, "new storage on the first frames back from playback", (double)p->return_makes,
                    0, "", !p->returns ? V_SKIP : p->return_makes == 0 ? V_PASS : V_FAIL,
                    !p->returns ? "the playback screen never came up" : NULL);
            /* Ticket 84: those frames on their own, not diluted by the playback screen's. */
            bs_bench_back_verdict bv = bs_bench_back_judge(&p->back, p->returns);
            if (!p->returns)
                snprintf(p->back_note, sizeof p->back_note, "the playback screen never came up");
            else if (!p->back.intervals)
                snprintf(p->back_note, sizeof p->back_note, "none of the %ld frames back came straight after another",
                         p->back.frames);
            else
                snprintf(p->back_note, sizeof p->back_note, "%ld intervals of %ld frames, the longest %.1f ms",
                         p->back.intervals, p->back.frames, p->back.longest_ms);
            add_bar(bars, &nb, d->name, "missed vsyncs on the first frames back from playback",
                    bv == BS_BENCH_BACK_SKIP ? NAN : (double)p->back.missed, 0, "",
                    bv == BS_BENCH_BACK_PASS ? V_PASS : bv == BS_BENCH_BACK_FAIL ? V_FAIL : V_SKIP, p->back_note);
            /* Ticket 85 (US-4 C): never played, the phase drew a message
             * screen; none of its bars is judged on that. */
            if (bs_bench_return_skipped(p->returns))
                for (int k = first_bar; k < nb; k++) {
                    bars[k].v = V_SKIP;
                    bars[k].note = "skipped: the playback screen never came up (no Movie file reachable)";
                }
        }
        if (jf) {
            fprintf(jf, "%s    {\"name\": \"%s\", \"description\": \"%s\", ", first_json ? "" : ",\n", d->name, d->what);
            first_json = false;
            json_num(jf, "seconds", s, false);
            fprintf(jf, "\"frames\": %ld, \"late_frames\": %ld, ", p->frames, p->late_frames);
            fprintf(jf, "\"window_mode\": \"%s\", \"fullscreen_frames\": %ld, ", !p->frames ? "none" : fs ? "fullscreen" : "windowed",
                    p->fs_frames);
            if (d->animating)
                fprintf(jf, "\"frame_bar\": \"%s\", ", fs ? "missed_and_interval" : "cpu_gpu_p95_and_missed");
            json_num(jf, "interval_p50_ms", i50, false);
            json_num(jf, "interval_p99_ms", i99, false);
            fprintf(jf, "\"interval_source\": \"%s\", \"swap_intervals\": %ld, \"vsync_slots\": %ld, \"missed_vsyncs\": %ld, ",
                    "swap", (long)p->sw_int.n, p->slots, p->missed);
            { dv *sw = &p->sw_int; json_num(jf, "swap_interval_p50_ms", pct(sw, 50), false); json_num(jf, "swap_interval_p99_ms", pct(sw, 99), false); }
            json_num(jf, "missed_pct", missed_pct, false);
            fprintf(jf, "\"callback_intervals\": %ld, \"back_to_back_fps\": %.2f, \"back_to_back_fps_all\": %.2f, "
                        "\"fps_intervals\": %ld, \"fps_from_run_frame\": %d, ",
                    p->cb_slots, fps, fps_all, p->cont_n, b->owns ? BS_BENCH_FPS_RUN_START + 2 : 2);
            json_num(jf, "callback_interval_p50_ms", pct(&p->cb_int, 50), false);
            json_num(jf, "callback_interval_p99_ms", pct(&p->cb_int, 99), false);
            json_num(jf, "cpu_p50_ms", c50, false);
            json_num(jf, "cpu_p95_ms", c95, false);
            json_num(jf, "gpu_p95_ms", g95, false);
            json_num(jf, "cpu_gpu_p95_ms", t95, false);
            json_num(jf, "latency_p50_ms", l50, false);
            json_num(jf, "latency_p99_ms", l99, false);
            fprintf(jf, "\"wake_events\": %ld, ", p->wakes);
            json_num(jf, "wake_drain_max_ms", p->wake_max_ms, false);
            fprintf(jf, "\"ctx_switches\": %ld, \"main_thread_ctx_switches\": %ld, ", p->sw_all, p->sw_main);
            json_num(jf, "ctx_switches_per_s", sw_s, false);
            fprintf(jf, "\"loop_wakeups\": %ld, ", p->sleeps);
            fprintf(jf, "\"cards_shown\": %zu, \"cards_without_art\": %zu, \"card_frames_without_art\": %zu, "
                    "\"card_art_ready_n\": %zu, ",
                    p->cards_shown, p->cards_bare, p->card_frames_bare, p->art_lat.n);
            json_num(jf, "card_art_ready_p50_ms", pct(&p->art_lat, 50), false);
            json_num(jf, "card_art_ready_p95_ms", pct(&p->art_lat, 95), false);
            json_num(jf, "card_art_ready_max_ms", pct(&p->art_lat, 100), false);
            json_num(jf, "card_wait_all_p95_ms", wait_all(&p->art_lat, p->cards_shown, p->cards_bare, 95), false);
            json_num(jf, "card_wait_all_p99_ms", wait_all(&p->art_lat, p->cards_shown, p->cards_bare, 99), false);
            json_num(jf, "upload_frame_max_ms", p->upload_max_ms, false);
            json_num(jf, "upload_frame_max_any_ms", p->upload_max_any_ms, false);
            fprintf(jf, "\"returns\": %zu, \"return_frames\": %zu, \"return_new_storage\": %zu, ", p->returns,
                    p->return_frames, p->return_makes);
            fprintf(jf, "\"back_frames\": %ld, \"back_intervals\": %ld, \"back_missed_vsyncs\": %ld, ", p->back.frames,
                    p->back.intervals, p->back.missed);
            json_num(jf, "back_interval_max_ms", p->back.intervals ? p->back.longest_ms : NAN, false);
            json_num(jf, "return_new_storage_max_ms", p->return_make_max_ms, false);
            json_num(jf, "return_upload_frame_max_ms", p->return_frame_max_ms, false);
            json_num(jf, "return_storage_before_ms", p->return_storage_ms >= 0 ? p->return_storage_ms : NAN, false);
            {
                bs_art_io_summary io;
                bs_art_io_summarize_marks(p->io0, p->io1, false, &io);
                fprintf(jf, "\"art_io\": ");
                json_art_io(jf, &io);
                fprintf(jf, ", ");
            }
            if (d->idle) {
                fprintf(jf, "\"ctx_switches_by_thread\": [");
                for (int k = 0; k < p->top_n; k++) {
                    fprintf(jf, "%s{\"tid\": %lu, \"name\": ", k ? ", " : "", p->top[k].tid);
                    json_str(jf, p->top[k].who.name);
                    fprintf(jf, ", \"origin\": ");
                    json_str(jf, p->top[k].who.origin);
                    fprintf(jf, ", \"ours\": %s, \"ctx_switches\": %ld, \"loop\": %s}",
                            p->top[k].who.ours ? "true" : "false", p->top[k].n,
                            p->top[k].tid == b->main_tid ? "true" : "false");
                }
                fprintf(jf, "], ");
                bool known = p->switches_known;
                fprintf(jf, "\"own_ctx_switches\": %ld, ", p->split.ours);
                json_num(jf, "own_ctx_switches_per_s", known ? bs_bench_split_ours_per_s(&p->split) : NAN, false);
                fprintf(jf, "\"cursor_thread_ctx_switches\": %ld, ", p->split.compositor);
                json_num(jf, "cursor_thread_ctx_switches_per_s",
                         known ? bs_bench_split_compositor_per_s(&p->split) : NAN, false);
                fprintf(jf, "\"driver_ctx_switches\": %ld, ", p->split.driver);
                json_num(jf, "driver_ctx_switches_per_s", known ? bs_bench_split_driver_per_s(&p->split) : NAN,
                         false);
                fprintf(jf, "\"driver_threads\": %d, \"driver_threads_by_module\": ", p->split.driver_threads);
                json_modules(jf, &p->split);
                fprintf(jf, ", ");
            }
            if (b->pres_on) {
                bs_bench_present_sum ps;
                bs_bench_present_summarize(b->pres, b->pres_n, i, &ps);
                fprintf(jf, "\"presentation\": {\"presented\": %ld, \"discarded\": %ld, \"unanswered\": %ld, "
                            "\"zero_copy\": %ld, \"vsync\": %ld, \"hw_clock\": %ld, \"hw_completion\": %ld, "
                            "\"same_refresh\": %ld, \"runs\": %ld, \"run_start_frames\": %ld, "
                            "\"run_start_discarded\": %ld, \"run_start_same_refresh\": %ld, ",
                        ps.presented, ps.discarded, ps.unanswered, ps.zero_copy, ps.vsync, ps.hw_clock,
                        ps.hw_completion, ps.same_refresh, ps.runs, ps.start_frames, ps.start_discarded,
                        ps.start_same_refresh);
                json_num(jf, "zero_copy_pct", ps.presented ? 100.0 * (double)ps.zero_copy / (double)ps.presented : NAN,
                         false);
                json_num(jf, "discarded_gpu_ms", ps.discarded_gpu_ms, false);
                json_num(jf, "run_start_discarded_gpu_ms_per_run",
                         ps.runs ? ps.start_discarded_gpu_ms / (double)ps.runs : NAN, false);
                fprintf(jf, "\"msc_slots\": %ld, \"msc_missed\": %ld, ", ps.msc_slots, ps.msc_missed);
                json_num(jf, "swap_to_present_p50_ms", ps.latency_p50_ms >= 0 ? ps.latency_p50_ms : NAN, false);
                json_num(jf, "swap_to_present_p95_ms", ps.latency_p95_ms >= 0 ? ps.latency_p95_ms : NAN, true);
                fprintf(jf, "}, ");
            }
            json_num(jf, "gpu_busy_per_frame_ms", gpu_busy_per_frame(p), false);
            json_num(jf, "gpu_clock_mhz_mean", p->mhz.n ? mean(&p->mhz) : NAN, false);
            json_num(jf, "gpu_clock_top_mhz", p->mhz.n ? b->gpu_max_mhz : NAN, false);
            json_num(jf, "gpu_clock_mhz_p50", p->mhz.n ? pct(&p->mhz, 50) : NAN, false);
            json_num(jf, "process_cpu_pct", cpu_pct, !b->layers);
            if (b->layers) {
                fprintf(jf, "\"gpu_layers_ms\": {");
                for (int l = 0; l < b->ncols; l++) {
                    dv *ld = &p->layer[l];
                    fprintf(jf, "%s\"%s\": {", l ? ", " : "", bs_gfx_layer_names[l]);
                    json_num(jf, "mean", mean(ld), false);
                    json_num(jf, "p95", pct(ld, 95), true);
                    fprintf(jf, "}");
                }
                fprintf(jf, "}");
            }
            fprintf(jf, "}");
        }
    }
    if (jf) {
        fprintf(jf, "\n  ],\n");
        bs_art_io_summary io; /* the whole run, the pipeline's checks at start included */
        bs_art_io_summarize_marks(0, BS_ART_IO_MAX, true, &io);
        fprintf(jf, "  \"art_io\": ");
        json_art_io(jf, &io);
        fprintf(jf, ",\n");
    }

    fprintf(out, "\ncolumns: int = swap-to-swap ms between back-to-back frames (the compositor's callback stamps are in the JSON);\n"
           "miss%% = missed vsyncs over vsync slots, from swap-to-swap intervals of back-to-back frames (> 1.5 periods);\n"
           "cpu/gpu/c+g = frame CPU, GPU (GL_TIME_ELAPSED) and their sum, ms; lat = input to swap, ms;\n"
           "cpu%% = process CPU as a share of one core; sw/s, mainsw = %s (all threads per\n"
           "second, main thread total); late = frames swapped 600 ms or more into the phase (standby: BIGSCREEN_BENCH_STANDBY_GRACE_S).\n",
           bs_bench_os_switches_label);
    fprintf(out, "\ncard art per phase: shown = cards that came on screen, bare = of them without their art (bare\n"
           "frames: card draws without it), ready = ms from on screen to its art drawn, for the bare ones (p50/p95/max,\n"
           "count), upload max = the loop's texture work in one animating frame (any frame), ms (0 with the upload thread):\n");
    fprintf(out, "%-12s %6s %6s %7s | %7s %7s %7s %5s | %6s %6s\n", "phase", "shown", "bare", "frames", "rdy50", "rdy95",
           "rdymax", "n", "upmax", "(any)");
    for (int i = 0; i < P_COUNT; i++) {
        phase *p = &b->ph[i];
        if (!p->ran || defs[i].silent)
            continue;
        fprintf(out, "%-12s %6zu %6zu %7zu | %7.1f %7.1f %7.1f %5zu | %6.2f %6.2f\n", defs[i].name, p->cards_shown, p->cards_bare,
               p->card_frames_bare, pct(&p->art_lat, 50), pct(&p->art_lat, 95), pct(&p->art_lat, 100), p->art_lat.n,
               p->upload_max_ms, p->upload_max_any_ms);
    }
    for (int i = 0; i < P_COUNT; i++) {
        phase *p = &b->ph[i];
        if (!p->ran || !p->returns)
            continue;
        fprintf(out, "\nthe way back from playback (ticket 41), %s: %zu returns (stand-in Player loads %u), %zu frames watched; "
               "new storage on them %zu (slowest %.2f ms), the most a frame's texture work took %.2f ms; storage made "
               "before the first frame back: %s\n",
               defs[i].name, p->returns, bs_bench_player_loads(), p->return_frames, p->return_makes,
               p->return_make_max_ms, p->return_frame_max_ms, p->return_storage_ms >= 0 ? "yes" : "none");
        if (p->return_storage_ms >= 0)
            fprintf(out, "  (the slowest of that: %.2f ms)\n", p->return_storage_ms);
    }
    if (b->return_skipped)
        fprintf(out, "\nthe way back from playback (ticket 41) was not measured: Play showed a message (no Movie file\n"
               "reachable through [[path_map]]), so the rest of the return phase and all of its bars are skipped\n");
    bs_art_store_stats store;
    if (bs_art_store_read_current(&store) && store.asked != BS_ART_STORE_FILES)
        fprintf(out, "\nart store (ticket 37b): %s%s, first open %.1f ms, first queries %.1f ms, import %s; %zu reads from "
               "the store, %zu from the files, %zu imported this run (open = the lookup, read = the blob read)\n",
               bs_art_store_names[store.kind], store.fell_back ? " (corrupt: fell back to the files)" : "",
               store.open_ms, store.index_ms,
               store.import_ms >= 0 ? (store.import_done ? "done this run" : "partial this run")
                                    : (store.import_done ? "done before" : "none"),
               store.hits, store.misses, store.imported);
    fprintf(out, "\nart I/O per phase (ticket 37; loads finished in the phase): files, ms in all, open+read share,\n"
           "p95 ms of open, read, decode and upload (the exit log's \"art io:\" lines have the rest):\n");
    fprintf(out, "%-12s %6s %8s %6s | %7s %7s %7s %7s\n", "phase", "files", "ms", "o+r%", "open95", "read95", "dec95",
           "up95");
    for (int i = 0; i < P_COUNT; i++) {
        phase *p = &b->ph[i];
        if (!p->ran || p->io1 == p->io0)
            continue;
        bs_art_io_summary io;
        bs_art_io_summarize_marks(p->io0, p->io1, false, &io);
        const bs_art_io_cell *c = io.cell[BS_ART_IO_KINDS];
        fprintf(out, "%-12s %6zu %8.1f %6.1f | %7.3f %7.3f %7.3f %7.3f\n", defs[i].name, io.files[BS_ART_IO_KINDS],
               io.total_ms, 100.0 * io.open_read_share, c[BS_ART_IO_OPEN].p95_ms, c[BS_ART_IO_READ].p95_ms,
               c[BS_ART_IO_DECODE].p95_ms, c[BS_ART_IO_UPLOAD].p95_ms);
    }
    if (b->layers) {
        fprintf(out, "\nGPU ms per frame by layer (mean/p95):\n%-12s", "phase");
        for (int l = 0; l < b->ncols; l++)
            fprintf(out, " %11s", bs_gfx_layer_names[l]);
        fprintf(out, "\n");
        for (int i = 0; i < P_COUNT; i++) {
            if (!b->ph[i].ran || !b->ph[i].layer[0].n)
                continue;
            fprintf(out, "%-12s", defs[i].name);
            for (int l = 0; l < b->ncols; l++) {
                dv *d = &b->ph[i].layer[l];
                fprintf(out, " %5.2f/%5.2f", mean(d), pct(d, 95));
            }
            fprintf(out, "\n");
        }
    }
    bool busy_known = false;
    for (int i = 0; i < P_COUNT; i++)
        busy_known = busy_known || (b->ph[i].ran && !isnan(gpu_busy_per_frame(&b->ph[i])));
    if (busy_known) {
        /* Ticket 42: a GL timer spans whatever else the GPU ran meanwhile
         * (the compositor, preempting); the kernel's count is ours only,
         * the upload thread's work included. */
        fprintf(out, "\nGPU busy, this process only (the kernel's per-client count, the upload thread's included),\n"
               "ms a frame drawn, against the GL timer's mean (which also spans other processes' work):\n");
        for (int i = 0; i < P_COUNT; i++) {
            const phase *p = &b->ph[i];
            if (p->ran && p->frames > 0 && !isnan(gpu_busy_per_frame(p)))
                fprintf(out, "  %-12s busy %5.2f, timer mean %5.2f\n", defs[i].name, gpu_busy_per_frame(p), mean(&p->gpu));
        }
    }
    bool clock_known = false;
    for (int i = 0; i < P_COUNT; i++)
        clock_known = clock_known || (b->ph[i].ran && b->ph[i].mhz.n);
    if (clock_known) {
        /* Ticket 42: the GPU's governor clocks down when the GPU has little
         * to do (KWin not compositing us, for one), and the same frame then
         * takes longer: gpu ms are time, not work. */
        fprintf(out, "\nGPU clock while each frame runs (sysfs, sampled at its swap), MHz mean and p50 of a %.0f top, beside\n"
               "the GPU ms mean/p95 (the same work takes longer at a lower clock):\n", b->gpu_max_mhz);
        for (int i = 0; i < P_COUNT; i++) {
            phase *p = &b->ph[i];
            if (p->ran && p->mhz.n)
                fprintf(out, "  %-12s %5.0f / %5.0f MHz; gpu %5.2f/%5.2f\n", defs[i].name, mean(&p->mhz), pct(&p->mhz, 50),
                       mean(&p->gpu), pct(&p->gpu, 95));
        }
    }
    if (b->pres_on) {
        /* Tickets 42 and 43: what the compositor did with each frame. */
        fprintf(out, "\npresentation feedback (the compositor's, per frame): presented or discarded (replaced before it\n"
               "was shown); zero copy = scanned out from our buffer (no composite; KWin sets it from 6.8 on, never\n"
               "before); vsync = presented at a vblank;\n"
               "2-in-1 = presented in the refresh the frame before already was (an extra frame); run start = a\n"
               "run's frames 2-%d (KWin answers their callbacks early); missed = vblanks between frames of a run\n"
               "with no new frame, by the compositor's counter; light = swap to presented, p50/p95 ms:\n",
               BS_BENCH_PRESENT_RUN_START_LAST);
        for (int i = 0; i < P_COUNT; i++) {
            const phase *p = &b->ph[i];
            if (!p->ran || !p->frames)
                continue;
            bs_bench_present_sum ps;
            bs_bench_present_summarize(b->pres, b->pres_n, i, &ps);
            double pp = ps.presented ? 100.0 / (double)ps.presented : 0;
            fprintf(out, "  %-12s presentation: %ld presented, %ld discarded%s, zero-copy %.0f%%, vsync %.0f%%, "
                   "hw-clock %.0f%%, hw-completion %.0f%%, 2-in-1 %ld; run start: %ld frames, %ld discarded, %ld "
                   "2-in-1, GPU thrown away %.2f ms/run; missed %ld/%ld; light %.1f/%.1f\n",
                   defs[i].name, ps.presented, ps.discarded, ps.unanswered ? " (some unanswered)" : "",
                   pp * (double)ps.zero_copy, pp * (double)ps.vsync, pp * (double)ps.hw_clock,
                   pp * (double)ps.hw_completion, ps.same_refresh, ps.start_frames, ps.start_discarded,
                   ps.start_same_refresh, ps.runs ? ps.start_discarded_gpu_ms / (double)ps.runs : 0, ps.msc_missed,
                   ps.msc_slots, ps.latency_p50_ms, ps.latency_p95_ms);
        }
    }
    capacity_report(b, jf, out);
    fprintf(out, "\nwake events and the longest drain (workers into the core, on the loop thread):\n");
    for (int i = 0; i < P_COUNT; i++)
        if (b->ph[i].ran && b->ph[i].wakes)
            fprintf(out, "  %-12s %ld wakes, longest %.1f ms\n", defs[i].name, b->ph[i].wakes, b->ph[i].wake_max_ms);
    for (int i = 0; i < P_COUNT; i++) {
        const phase *p = &b->ph[i];
        if (!p->ran || !defs[i].idle)
            continue;
        double s = secs(p);
        fprintf(out, "\n%s: the loop woke %ld times (%.2f/s). Threads by %s, most first:\n", defs[i].name, p->sleeps,
               s > 0 ? (double)p->sleeps / s : 0, bs_bench_os_switches_label);
        if (!p->top_n)
            fprintf(out, "  none\n");
        for (int k = 0; k < p->top_n; k++)
            fprintf(out, "  %6ld  %6.2f/s  tid %-8lu %s [%s]%s\n", p->top[k].n, s > 0 ? (double)p->top[k].n / s : 0,
                   p->top[k].tid, p->top[k].who.name, p->top[k].who.compositor ? "compositor cursor"
                                            : p->top[k].who.ours  ? "ours"
                                                                  : "driver/OS",
                   p->top[k].tid == b->main_tid ? " [the loop]" : "");
        if (p->switches_known) {
            char mods[512];
            modules_text(&p->split, mods, sizeof mods);
            fprintf(out, "  bigscreen's own threads %.2f/s; driver/OS threads %.2f/s, %d at >= %.0f/s: %s\n",
                   bs_bench_split_ours_per_s(&p->split), bs_bench_split_driver_per_s(&p->split),
                   p->split.driver_threads, BS_BENCH_DRIVER_ACTIVE_PER_S, mods);
            fprintf(out, "  SDL's Wayland cursor thread (compositor-driven, outside the bar) %.2f/s\n",
                   bs_bench_split_compositor_per_s(&p->split));
        }
    }
    fprintf(out, "\ndriver baseline (one plain GL window and context, before the renderer and workers): ");
    if (!b->base_from) {
        fprintf(out, "baseline unknown\n");
    } else if (b->base_split.secs > 0) {
        char mods[512];
        modules_text(&b->base_split, mods, sizeof mods);
        fprintf(out, "%d driver/OS threads at >= %.0f/s, %.2f/s in all, over %.1f s here: %s\n", b->drv_base.threads,
               BS_BENCH_DRIVER_ACTIVE_PER_S, b->drv_base.rate, b->base_split.secs, mods);
    } else {
        fprintf(out, "%d driver/OS threads, %.2f/s, from %s\n", b->drv_base.threads, b->drv_base.rate, b->base_from);
    }
    if (b->base_from)
        fprintf(out, "  the guard fails on more such threads while idle, or a rate over baseline x %.2f + %.1f/s (%.2f/s)\n",
               BS_BENCH_DRIVER_RATE_FACTOR, BS_BENCH_DRIVER_RATE_SLACK_PER_S,
               bs_bench_driver_rate_limit(b->drv_base.rate));
    fprintf(out, "\ncold start to the first Home frame with cards: ");
    if (b->cold_ms < 0)
        fprintf(out, "never reached Home with cards\n");
    else if (b->base_pause_ms > 0)
        fprintf(out, "%.0f ms (less the %.0f ms driver baseline sample, plus the %.0f ms of the Display adapter's and the core's opening it hid)\n",
               b->cold_ms, b->base_pause_ms, b->cold_hidden_ms);
    else
        fprintf(out, "%.0f ms\n", b->cold_ms);
    add_bar(bars, &nb, "load", "cold start to Home", b->cold_ms < 0 ? NAN : b->cold_ms, COLD_START_BAR_MS, "ms",
            b->cold_ms >= 0 && b->cold_ms < COLD_START_BAR_MS ? V_PASS : V_FAIL,
            b->cold_ms < 0 ? "Home never showed cards (sync the catalog first)" : NULL);
    if (b->standby_s <= 0)
        add_bar(bars, &nb, "standby", "frames drawn in standby", NAN, 0, "", V_SKIP,
                "not run: set BIGSCREEN_BENCH_STANDBY_S on the machine with the TV");
    if (b->writes_known) /* ticket 85: the script must not change the Household's state */
        add_bar(bars, &nb, "run", "rows of the Household's state written to state.db", (double)(b->writes1 - b->writes0),
                0, "", bs_bench_state_untouched(b->writes0, b->writes1) ? V_PASS : V_FAIL,
                bs_bench_state_untouched(b->writes0, b->writes1)
                    ? NULL
                    : "a sort, filter, Watch State, follow or track choice was saved during the run");
    if (!b->complete) /* ticket 80: the phases so far may all hold; the run doesn't */
        add_bar(bars, &nb, "run", "the script ran to its end", NAN, NAN, "", V_FAIL, b->stop_note);

    if (b->trace_path) {
        bs_osfile_replace trace;
        if (bs_osfile_replace_begin(&trace, b->trace_path, 0666) == 0) {
            FILE *tf = trace.file;
            fprintf(tf, "phase begin_ms cpu_ms gpu_ms swap_ms interval_ms wait_from_ms wait_to_ms callback_stamp_ms\n");
            for (size_t i = 0; i < b->trace_n; i++) {
                const trace_rec *t = &b->trace[i];
                fprintf(tf, "%s %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f", t->phase >= 0 ? defs[t->phase].name : "-", t->begin,
                        t->cpu, t->gpu, t->swap, t->interval, t->w0, t->w1, t->cb);
                fprintf(tf, " draws=%ld", t->draws);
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
    }
    bool all = true;
    fprintf(out, "\nbars:\n");
    if (jf)
        fprintf(jf, "  \"bars\": [\n");
    int json_bars = 0;
    for (int i = 0; i < nb; i++) {
        const bar *r = &bars[i];
        if (r->v == V_INFO && isnan(r->value)) { /* a list, not a number */
            fprintf(out, "  info  %-12s %s: %s\n", r->phase, r->what, r->note);
            continue;
        }
        /* Information with a number (ticket 60: fullscreen's CPU+GPU p95, the
         * capacity diagnostic): shown against the limit, not judged. */
        const char *vs = r->v == V_PASS ? "PASS" : r->v == V_FAIL ? "FAIL" : r->v == V_INFO ? "info" : "skip";
        if (r->v == V_FAIL)
            all = false;
        fprintf(out, "  %s  %-12s %-52s ", vs, r->phase, r->what);
        if (isnan(r->value))
            fprintf(out, "n/a");
        else
            fprintf(out, "%.2f%s (limit %.2f%s%s)", r->value, r->unit, r->limit, r->unit, r->v == V_INFO ? ", not judged" : "");
        if (r->note)
            fprintf(out, "  [%s]", r->note);
        fprintf(out, "\n");
        if (jf) {
            fprintf(jf, "%s    {\"phase\": \"%s\", \"bar\": ", json_bars++ ? ",\n" : "", r->phase);
            json_str(jf, r->what);
            fprintf(jf, ", ");
            json_num(jf, "value", r->value, false);
            json_num(jf, "limit", r->limit, false);
            if (r->note) {
                fprintf(jf, "\"note\": ");
                json_str(jf, r->note);
                fprintf(jf, ", ");
            }
            fprintf(jf, "\"result\": \"%s\"}", vs);
        }
    }
    if (jf && json_bars)
        fprintf(jf, "\n");
    fprintf(out, "\n%s\n", all ? "bench: all bars held" : "bench: BARS FAILED");
    if (jf) {
        fprintf(jf, "  ],\n  \"complete\": %s, ", b->complete ? "true" : "false");
        if (!b->complete) {
            fprintf(jf, "\"stopped\": ");
            json_str(jf, b->stop_note);
            fprintf(jf, ", ");
        }
        /* What the JSON can say: the write's own outcome is known after it. */
        fprintf(jf, "\"pass\": %s\n}\n", bs_bench_run_passes(all, b->complete, b->gave_up, true) ? "true" : "false");
    }
    bool written = jf && bs_osfile_replace_commit(&json, false) == 0;
    if (written)
        fprintf(out, "JSON written to %s\n", b->json_path);
    else /* ticket 81: an older JSON there may say "pass" */
        fprintf(out, "couldn't write %s: the run fails (BIGSCREEN_BENCH_JSON says where it goes)\n", b->json_path);
    bool pass = bs_bench_run_passes(all, b->complete, b->gave_up, written);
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
    fixture_fill(&p->sw_int, (size_t)iv, period * 0.93, period * 0.19);
    if (late_every > 0 && iv > 0)
        for (long k = 0; k < iv; k += (long)late_every)
            p->sw_int.v[k] = period * 2.11; /* a late frame now and then */
    for (size_t k = 0; k < p->sw_int.n; k++) {
        double d = p->sw_int.v[k];
        double slots = floor(d / period + 0.5);
        if (slots < 1)
            slots = 1;
        p->slots += (long)slots;
        if (d > 1.5 * period)
            p->missed += (long)slots - 1;
        p->all_ms += d;
        p->all_n++;
        if (k % 5 != 0) {
            p->cont_ms += d;
            p->cont_n++;
        }
    }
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
        bs_bench_back_add(&ret->back, k % 60 == 0 ? -1 : k == 97 ? per * 2.07 : per * 1.01, per);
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
