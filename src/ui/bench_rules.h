/*
 * The idle wakeup bar's rules for `--bench` (bench.c; ticket 24's
 * amendment, 2026-11-10). Pure, so tests/ui/ runs them on every OS.
 *
 *   - The bar: bigscreen's own threads (the loop, our worker threads,
 *     SDL's and mpv's) wake under 1/s while idle.
 *   - Driver and OS threads are reported beside it, by module, not judged.
 *   - The guard: the idle phase may not show more driver/OS threads waking
 *     at 1/s or more than one plain GL window and context does on the same
 *     machine (the baseline), nor a materially higher driver/OS rate, so a
 *     driver thread our design causes (a second GL context left alive)
 *     still counts against us.
 *
 *   - SDL's Wayland cursor thread is neither: the compositor drives the
 *     cursor surface (about 1.4 wakeups/s on KDE), so it sits outside the
 *     bar (decision 2026-11-11) and outside the guard, and is reported as
 *     its own line, so it isn't hidden. Nothing else is exempt.
 *
 * Which threads are ours is per OS: bench_os_win32.c asks
 * bs_bench_module_is_ours of each thread's start module, bench_os_linux.c
 * asks bs_bench_comm_is_driver of its comm.
 */
#ifndef BS_UI_BENCH_RULES_H
#define BS_UI_BENCH_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/action.h"
#include "core/screen_model.h"

#define BS_BENCH_IDLE_WAKE_BAR_PER_S 1.0
/* A driver/OS thread waking this often counts as one of the "driver
 * threads" the guard compares. */
#define BS_BENCH_DRIVER_ACTIVE_PER_S 1.0
/* "Materially higher": over baseline x factor + slack. */
#define BS_BENCH_DRIVER_RATE_FACTOR 1.25
#define BS_BENCH_DRIVER_RATE_SLACK_PER_S 1.0
#define BS_BENCH_MAX_MODULES 16

/* Windows: whether a thread that started in `module` (a file name or a
 * path; any case) is bigscreen's: bigscreen.exe, SDL3.dll, libmpv-2.dll,
 * or the UCRT's thread start (ucrtbase.dll), where our pthreads, SDL's and
 * mpv's threads begin. Unknown ("" or "?") counts as ours, which can only
 * make the bar harder. */
bool bs_bench_module_is_ours(const char *module);

/* Linux: whether a thread's comm names a GPU driver's thread: Mesa's
 * queues ("kwin_way:gdrv0", "firefox:disk$0", "plasma:traceq0": the process
 * name, a colon, the queue's name and its index) and llvmpipe's ("llvmpipe-3").
 * Everything else in the process is ours. */
bool bs_bench_comm_is_driver(const char *comm);

/* Linux: whether a thread's comm is SDL's Wayland cursor thread. SDL3 names
 * it "wl_cursor_surface" (src/video/wayland/SDL_waylandmouse.c); comm keeps
 * 15 characters, "wl_cursor_surfa". Matches that prefix and nothing else. */
bool bs_bench_comm_is_wayland_cursor(const char *comm);

/* One thread's context switch count so far (bench_os.h fills them). */
typedef struct bs_bench_switches {
    unsigned long tid;
    long long count;
} bs_bench_switches;

/* A thread's wakeups between two snapshots (ticket 83, US-11): its count
 * since `snap`; a thread missing there started in between (or took an
 * ended thread's id), and its starting is a wakeup, so it counts all of
 * its switches and at least 1 (a new thread that spins never blocks). */
long bs_bench_thread_wakes(const bs_bench_switches *snap, int snap_n, const bs_bench_switches *now);
/* Threads in `snap` missing from `now`: they ended in between, and each
 * counts as one wakeup. Nothing tells whose they were, so they count as
 * ours (the stricter side). */
int bs_bench_threads_gone(const bs_bench_switches *snap, int snap_n, const bs_bench_switches *now, int now_n);

/* The idle phase's process CPU bar (ticket 83): under 1% of one core over
 * the phase (ADR 0004 quotes 1% in standby). It sees a thread that spins
 * or polls with sched_yield, which never blocks and so barely shows in
 * the voluntary switches the wakeup bar counts on Linux. */
#define BS_BENCH_IDLE_CPU_BAR_PCT 1.0
/* Process CPU over a window as a share of one core, %; 0 for an empty
 * window. */
double bs_bench_cpu_pct(double cpu_ms, double wall_ms);
bool bs_bench_idle_cpu_ok(double cpu_pct);

/*
 * The frames back from playback, judged on their own (ticket 84, US-12):
 * the return phase spends most of its vsync slots on the playback screen,
 * which under --bench draws every vsync with nothing to render, so its
 * missed-vsync share and CPU+GPU p95 are mostly those empty frames. The
 * first 60 frames after the playback screen goes (textures.h's return
 * window) get their own bar: none of them missed a vsync.
 */
/* Vsyncs missed by one swap-to-swap interval of back-to-back frames:
 * over 1.5 periods, round(interval / period) - 1; else none (the frame
 * accounting's rule, below). */
long bs_bench_interval_missed(double interval_ms, double period_ms);

/*
 * The script is closed-loop where it matters (ticket 85, US-4): before each
 * phase's first step and after each navigation it checks the Screen Model,
 * and it never sends Select unless the focused item is the one it means.
 * A check that fails stops the run, named by the step (ticket 80's bar).
 */
typedef enum bs_bench_expect {
    BS_BENCH_EXPECT_HOME,        /* Home is the content screen, nothing over it, the rail without focus */
    BS_BENCH_EXPECT_RAIL_MOVIES, /* the rail has focus, on Movies */
    BS_BENCH_EXPECT_GRID,        /* the Movies grid, nothing over it, its letter strip shown, focus on a Movie */
    BS_BENCH_EXPECT_STRIP_TOP,   /* the Movies grid, focus on the letter strip's first slot, '#' */
    BS_BENCH_EXPECT_STRIP,       /* the Movies grid, focus on the letter strip */
    BS_BENCH_EXPECT_MOVIE_PAGE,  /* a Movie page, nothing over it */
    BS_BENCH_EXPECT_PLAY,        /* a Movie page, focus on its primary button (Play, Resume) */
    BS_BENCH_EXPECT_MENU,        /* the Menu over the content */
    BS_BENCH_EXPECT_PLAYING,     /* the playback screen, playing */
    BS_BENCH_EXPECT_STOP_ASKED,  /* "Stop watching?" up, focus on "Stop" */
    BS_BENCH_EXPECT_GRID_SCREEN, /* the Movies grid, nothing over it (focus anywhere on it) */
    BS_BENCH_EXPECT_COUNT
} bs_bench_expect;
/* "the Movies grid with focus on a Movie", for the failing bar. */
const char *bs_bench_expect_name(bs_bench_expect e);
/* True when the model is as `e` says; otherwise `saw` (may be NULL) says
 * what it is: "saw movie_page, the menu over it, focus 0/2". */
bool bs_bench_expect_check(const bs_screen_model *m, bs_bench_expect e, char *saw, size_t n);

/* The script needs both grids sorted A–Z with no filter (ticket 85: its
 * letter-strip steps, and with another sort its Ups reach the header,
 * where Select would change and save the sort). True, with the sentence
 * the bench refuses to start with in `out`, when `grid` ("Movies",
 * "Series") isn't. */
bool bs_bench_grid_refuses(const char *grid, bool az, const char *sort_label, bool unwatched_only, char *out,
                           size_t n);
/* No row of the Household's state written during the run (ticket 85:
 * bs_core_household_writes before the script and at its end). */
bool bs_bench_state_untouched(uint64_t before, uint64_t after);
/* The return phase never played (no Movie file reachable, so the playback
 * screen showed a message): its bars are skipped, not judged on the
 * message screen's frames (ticket 85, US-4 C). script_skipped: the script
 * saw the message and skipped the phase, which a return counted when the
 * message screen went away does not undo (Codex R2L-2). */
bool bs_bench_return_skipped(size_t returns, bool script_skipped);

/*
 * The idle phase waits for the Artwork Pipeline (ticket 256; winbox's
 * first run after an upgrade: 133 images made during idle, 225 own-thread
 * wakeups/s and 96.7% CPU, where the next run measured 0.10/s). Before the
 * script starts, the bench waits until the pipeline has nothing queued or
 * in flight (bs_artwork_busy), for at most BS_BENCH_ART_WAIT_CAP_MS.
 *
 * Why 60 s: winbox's pipeline made 133 images inside the 10 s idle
 * phase, about 13 a second, so a minute covers some 800, a whole grid's
 * posters re-made; much longer and a cold cache (thousands of downloads
 * over the LAN) would hold the bench for many minutes before it measures
 * anything, which the cap exists to prevent.
 */
#define BS_BENCH_ART_WAIT_CAP_MS 60000.0
typedef enum bs_bench_art_gate {
    BS_BENCH_ART_WAIT, /* busy, under the cap: the script doesn't start yet */
    BS_BENCH_ART_GO,   /* quiet (or no pipeline to ask): start */
    BS_BENCH_ART_GO_BUSY, /* the cap reached while busy: start anyway (the idle bars say so if it made images) */
} bs_bench_art_gate;
/* `known`: there is a pipeline to ask; `busy`: bs_artwork_busy says so;
 * `waited_ms`: since the bench began waiting for it. */
bs_bench_art_gate bs_bench_art_gate_for(bool known, bool busy, double waited_ms);
/* Whether the idle phase's bars are skipped, with the note
 * "measured while artwork was busy: N images made": images were made
 * during the phase. A skip, not a fail: the wakeups and CPU were the
 * pipeline's real work (images made), not idle's, and a first run after
 * an upgrade or on a cold cache must not fail the release for it. A real
 * idle regression still fails: with no image made during the phase the
 * bars are judged as before, so a loop, a timer or a pipeline busy without
 * producing anything (stuck, spinning) is caught. */
bool bs_bench_idle_art_busy(size_t images_made);

/* Home's phases must not depend on how long the Household's rows are
 * (linuxbox, 2026-11-13: a Continue Watching row of a few cards). The
 * home-scroll's held Left is let go at the row's first card: held on, its
 * repeat went on to the rail, and the next phase's check stopped the run.
 * True when a held Left is to be let go (or not started): focus on the
 * first card of the focused row, or anywhere but a row (the rail, an
 * overlay, no focus). */
bool bs_bench_hold_left_done(const bs_screen_model *m);
/* The home-fanart phase's moves: focus changes between and along the rows
 * that can never reach the rail whatever the rows' lengths (no Left: a
 * Left on a row's first card goes to the rail). */
extern const bs_action bs_bench_fanart_moves[];
extern const size_t bs_bench_fanart_move_count;

/* The movies-grid phase's moves (ticket 163), as next20 (47e22c9) ran
 * them: Down held 5 s, Up held 3 s, five Page Downs, Right held 2.5 s,
 * then 3 s more of the phase with nothing pressed. The script had End and
 * Home (then the first and last Actions) after the Right hold, but no grid
 * handled them until batch 12 (4ce3949), so they changed nothing and the
 * phase measured the moves above; working, they jumped to the grid's last
 * and first posters (cards shown went from 707 to about 900 on the dev
 * box). They are gone, their time kept. A hold's time is scaled by the
 * short run's k; `after_ms` (to the next move, or the phase's end) isn't. */
typedef struct bs_bench_move {
    bs_action action;
    int hold_ms; /* 0: a tap */
    int after_ms;
    /* A hold let go early where bs_bench_held_done says (ticket 191: the
     * Up hold, at the grid's top row). */
    bool guarded;
} bs_bench_move;
extern const bs_bench_move bs_bench_grid_moves[];
extern const size_t bs_bench_grid_move_count;

/*
 * The Movies grid's steps on any catalog size (ticket 191; 0.3.0-rc.1's
 * headless bench, 52 Movies in 8 rows: the 3 s Up hold climbed past the
 * top row into the sort/filter header, the Page Downs did nothing there,
 * the Right hold moved it to "Unwatched only", and fast-scroll's Rights
 * and Ups stayed in it, so "Select on the letter strip's '#'" stopped the
 * run. The End and Home taps ticket 163 removed had dragged focus back.)
 */
/* Whether a held Up is to be let go (or not started): focus on the grid's
 * top row, or anywhere but the grid. */
bool bs_bench_hold_up_done(const bs_screen_model *m);
/* bs_bench_hold_left_done for a Left, bs_bench_hold_up_done for an Up;
 * false for any other Action (held its full time). */
bool bs_bench_held_done(const bs_screen_model *m, bs_action held);
/* The next move onto the Movies grid's letter strip from wherever focus is
 * on the grid screen: Down out of the header, Right along a grid row (its
 * last poster's Right enters the strip, a short last row's too). False
 * when focus is on the strip already, or not on that screen (the check
 * after says what it saw). */
bool bs_bench_to_strip_move(const bs_screen_model *m, bs_action *move);
/* The next move to the first column of a full grid row, so the six Rights
 * of pages and return stay on Movies: Up out of a short last row, then
 * Left to column 0. False when there (or focus isn't on a poster). */
bool bs_bench_to_column0_move(const bs_screen_model *m, bs_action *move);

/* The row home-scroll runs on (ticket 161; winbox, 2026-11-13: a
 * Continue Watching row of one card, where its taps and holds moved
 * nothing and the phase drew no frames to judge). Before the phase, the
 * script moves focus Down to the first Home row with at least
 * BS_BENCH_SCROLL_ROW_MIN cards; with none, the phase is skipped.
 *
 * Why 12: the phase is 6 Right taps (to the 7th card), Right held 2.6 s,
 * then Left held 1.6 s, at the Input Mapper's repeat (400 ms, then 8/s:
 * a hold of t ms moves 1 + (t - 400) / 125 + 1 cards, so the Left hold
 * moves 11). On 12 cards the Right hold's press and repeat take focus
 * from the 7th card to the 12th (4 of its moves are the repeat's), and
 * the Left hold then runs its whole 1.6 s along the row, its last repeat
 * landing on the first card; on any shorter row it is let go early. 12
 * cards are also three screens of landscape cards (4 fit across) and a
 * screen and a half of posters (8 fit), so the slides bring new cards in
 * throughout. Longer rows (up to BS_HOME_ROW_CAP, 20) give the Right
 * hold's repeat more to do. */
#define BS_BENCH_SCROLL_ROW_MIN 12
/* The first section (in the model's order) that is a row of at least
 * BS_BENCH_SCROLL_ROW_MIN cards: its index, or -1 for none. */
int bs_bench_scroll_row(const bs_screen_model *m);
/* Downs that take focus from the row it is on to section `row`: 0 already
 * there; -1 when `row` is -1, focus isn't on a row of the content (the
 * rail, an overlay, no focus) or `row` is above it (the script never goes
 * Up to it). */
int bs_bench_downs_to_row(const bs_screen_model *m, int row);

/*
 * The cold start counts the opening done beside the window (ticket 86,
 * US-5; the reviewer's option a). In a plain launch the Display adapter
 * and the core open on their own threads while the window starts, and the
 * window waits for each where it needs it (its join: the adapter in
 * bs_workers_start, the core in await_core). Under --bench the loop sleeps
 * in the driver baseline's sample meanwhile, and the sample is taken off
 * the cold start, so work that finished during it looked free. The run is
 * replayed without the pause: the window reaches its first join `pause`
 * earlier, waits there until that thread is done, does its own work up to
 * the next join as measured, and so on; what that adds over the measured
 * path, less the pause, is added back. All on the loop clock.
 */
typedef struct bs_bench_join {
    double at;   /* the window reached it (before any wait); < 0 unknown */
    double done; /* the thread finished; < 0: nothing to wait for (opened on the main thread, or unknown) */
} bs_bench_join;
/* The ms to add to the measured cold start, for joins in the order the
 * window reached them; 0 with no pause, or with a join unknown or before
 * the pause ended. */
double bs_bench_cold_hidden_ms(double pause_from, double pause_to, const bs_bench_join *joins, size_t n);

/* Whether `name` is in one of `path_list`'s folders (a POSIX PATH, ':'
 * between; an empty entry is the current folder), as `is_exec(path, ctx)`
 * says of each candidate. The bench checks for kscreen-doctor this way
 * before BIGSCREEN_BENCH_DPMS needs it (ticket 79b, US-20: run in the
 * background, its absence was never logged). */
bool bs_bench_path_has(const char *path_list, const char *name, bool (*is_exec)(const char *path, void *ctx),
                       void *ctx);

/*
 * The frame accounting behind every animating bar (ticket 93, US-15), one
 * phase's worth. Fed each swap-to-swap interval between back-to-back
 * frames (frames that followed straight on from each other, no sleep
 * between), with the frame's place in its run:
 *   - vsync slots: round(interval / period), at least 1;
 *   - missed: an interval over 1.5 periods missed slots - 1 vsyncs (every
 *     frame waits for the one before it to reach a vsync, so 1.5 periods
 *     or more means one was missed);
 *   - the frame rate bar counts an interval only where
 *     bs_bench_fps_counts says (with the frame callback, from a run's
 *     (BS_BENCH_FPS_RUN_START + 2)th frame);
 *   - every interval is kept, for the percentiles;
 *   - run starts (ticket 257): the misses of intervals ending at a run's
 *     2nd to BS_BENCH_RUN_START_LAST frame are also counted apart, with
 *     the runs (a run's 2nd frame starts one) and the runs with such a
 *     miss, so the report can show the hitch at the start of a motion
 *     after idle beside the steady state. Information only: `missed`
 *     still counts every miss, and the missed-vsyncs bar is unchanged.
 */
/* A run's start: its 2nd to 4th frames. linuxbox's KWin answers a run's
 * first callback at once with an old stamp, so frame 2 swaps early (6.5 ms
 * after frame 1) and frame 3 waits long (27 ms); ticket 43 saw the first
 * one or two callbacks answered early, which can put frame 4 off the beat
 * too. From frame 5 a run is on the display's beat (the frame rate bar
 * counts from there, BS_BENCH_FPS_RUN_START + 2), and presentation
 * feedback's run start is the same frames (BS_BENCH_PRESENT_RUN_START_LAST). */
#define BS_BENCH_RUN_START_LAST 4
typedef struct bs_bench_frames {
    long slots, missed;
    long runs;          /* runs with a 2nd frame (ticket 257) */
    long start_missed;  /* of `missed`, at a run's start */
    long start_slots;   /* of `slots`, at a run's start */
    long runs_start_missed; /* runs with a miss at their start */
    bool run_flagged;   /* the current run already counted there */
    long intervals;       /* back-to-back intervals */
    double intervals_ms;  /* their sum */
    long fps_intervals;   /* of them, those the frame rate bar counts */
    double fps_ms;        /* their sum */
    double *iv;           /* every interval, in order (sorted by bs_bench_pct) */
    size_t iv_n, iv_cap;
} bs_bench_frames;
/* A frame's place in its run of back-to-back frames: 1 after a sleep (or
 * the first frame), else one more than the frame before's. */
long bs_bench_run_place(long before, bool back_to_back);
/* Vsync slots one interval spans: round(interval / period), at least 1. */
long bs_bench_interval_slots(double interval_ms, double period_ms);
/* One back-to-back interval, ending at the run's `run_place`th frame. */
void bs_bench_frames_add(bs_bench_frames *f, double period_ms, double interval_ms, long run_place,
                         bool frame_callback);
/* Frames per second over the counted intervals (fps_only) or all of them;
 * 0 with none. */
double bs_bench_frames_fps(const bs_bench_frames *f, bool fps_only);
double bs_bench_frames_missed_pct(const bs_bench_frames *f);
/* Whether an interval ending at a run's `run_place`th frame is at its
 * start (2..BS_BENCH_RUN_START_LAST). */
bool bs_bench_run_start(long run_place);
void bs_bench_frames_free(bs_bench_frames *f);

/* The percentile every bench number uses: nearest rank, the smallest value
 * with at least p% of them at or below it (v sorted in place). NAN when
 * n is 0. */
double bs_bench_pct(double *v, size_t n, double p);
/* A percentile over `zeros` values of 0 followed by v[0..n) (card art's
 * wait over the cards shown, those ready counting 0 ms); v is sorted in
 * place. NAN when there are none. */
double bs_bench_pct_with_zeros(double *v, size_t n, size_t zeros, double p);

/* Ticket 84's frames back from playback (above), through the same
 * accounting as every animating phase.
 *
 * A run's start with the frame callback (ticket 167): a run's first two
 * intervals (ending at its 2nd and 3rd frames) are judged as one span,
 * missed = max(0, slots(i2 + i3) - 2). KWin answers a run's first callback
 * at once with an old stamp (linuxbox: frame 2 swapped 6.5 ms after frame
 * 1, then frame 3 waited 27 ms), which the per-interval rule counted as a
 * miss though nothing stalled; a real stall at the start (a span of 2.5
 * periods or more) still counts. Later intervals, and every interval
 * without the frame callback (swap interval 1: Windows, X11), are judged
 * one by one as before. */
typedef struct bs_bench_back {
    long frames;        /* frames in the return window */
    bs_bench_frames fr; /* the intervals of those drawn straight on from the frame before, and their misses */
    double longest_ms;  /* the longest of those intervals, 0 none */
    bool pending;       /* a run's first interval, waiting for its second (ticket 167) */
    double pending_ms, pending_period_ms;
} bs_bench_back;
/* One frame in the window, the `run_place`th of its run of back-to-back
 * frames (bs_bench_run_place); interval_ms < 0: not back to back (the loop
 * slept before it), so no interval is judged. */
void bs_bench_back_add(bs_bench_back *b, double interval_ms, double period_ms, long run_place, bool frame_callback);
/* The window's end: a run's first interval still waiting for its second is
 * judged on its own. Call before reading b->fr. */
void bs_bench_back_end(bs_bench_back *b);
typedef enum bs_bench_back_verdict {
    BS_BENCH_BACK_PASS,
    BS_BENCH_BACK_FAIL, /* a vsync missed */
    BS_BENCH_BACK_SKIP, /* the playback screen never came up, or no interval to judge */
} bs_bench_back_verdict;
bs_bench_back_verdict bs_bench_back_judge(const bs_bench_back *b, size_t returns);

/* Driver/OS threads that woke in a window, by module (Windows) or comm
 * (Linux), most wakeups first. */
typedef struct bs_bench_module {
    char name[64];
    int threads; /* that woke at all */
    int active;  /* of them, at BS_BENCH_DRIVER_ACTIVE_PER_S or more */
    long n;      /* wakeups */
} bs_bench_module;

/* One window's wakeups, split. */
typedef struct bs_bench_split {
    double secs;
    long ours, driver;  /* wakeups */
    long compositor;    /* wakeups of the Wayland cursor thread: in neither */
    int driver_threads; /* driver/OS threads at BS_BENCH_DRIVER_ACTIVE_PER_S or more */
    bs_bench_module modules[BS_BENCH_MAX_MODULES];
    int module_n; /* past BS_BENCH_MAX_MODULES, the rest go in the last */
} bs_bench_split;

/* A window `secs` long, empty. */
void bs_bench_split_init(bs_bench_split *s, double secs);
/* One thread's `n` wakeups in the window, from `origin` (its module or
 * comm). Keeps the modules sorted. */
void bs_bench_split_add(bs_bench_split *s, const char *origin, bool ours, long n);
/* The Wayland cursor thread's `n` wakeups: counted apart from both sides. */
void bs_bench_split_add_compositor(bs_bench_split *s, long n);
double bs_bench_split_ours_per_s(const bs_bench_split *s);
double bs_bench_split_compositor_per_s(const bs_bench_split *s);
double bs_bench_split_driver_per_s(const bs_bench_split *s);

/* The driver/OS side of a window, or a baseline. */
typedef struct bs_bench_driver {
    bool known;
    int threads; /* at BS_BENCH_DRIVER_ACTIVE_PER_S or more */
    double rate; /* every driver/OS thread's wakeups per second */
} bs_bench_driver;

bs_bench_driver bs_bench_split_driver(const bs_bench_split *s);

/* BIGSCREEN_BENCH_DRIVER_BASELINE, "threads=1,rate=10.0" (either order,
 * spaces allowed). False, `out` untouched, unless both are there and
 * valid. */
bool bs_bench_parse_driver_baseline(const char *text, bs_bench_driver *out);

/* The highest driver/OS rate the guard lets through over a baseline. */
double bs_bench_driver_rate_limit(double baseline_rate);

typedef enum bs_bench_guard {
    BS_BENCH_GUARD_PASS,
    BS_BENCH_GUARD_MORE_THREADS, /* checked first */
    BS_BENCH_GUARD_HIGHER_RATE,
    BS_BENCH_GUARD_UNKNOWN, /* no baseline, or no idle reading */
} bs_bench_guard;

bs_bench_guard bs_bench_driver_guard(bs_bench_driver idle, bs_bench_driver baseline);

/*
 * The "back-to-back frame rate within 2% of the display's" bar (ticket 43).
 * Paced from the Wayland frame callback, every swap waits for its callback,
 * but a run's first swaps aren't on the display's beat. The first comes at
 * any point in a refresh period, and KWin, idle until then, answers the
 * run's first one or two callbacks at once, stamped with an old
 * presentation (the stamp before, or one from before the run), so the
 * second and third swaps come 1-10 ms after the one before; the next
 * interval is then long (a period and more) and the run settles on the
 * beat. The screen still shows at most one frame a refresh (a frame that
 * comes too soon replaces the one before it), so those intervals measure
 * the run's start, not its rate; on runs a dozen frames long (a page
 * opening) they made a 60 Hz output read 62-64 fps. So with the frame
 * callback the bar counts a run from its (BS_BENCH_FPS_RUN_START + 2)th
 * frame. With swap interval 1 (Windows, X11) every interval counts: there
 * a run's first frames going faster is the driver queueing ahead of the
 * display, which DwmFlush exists to stop (ADR 0004's amendment).
 */
#define BS_BENCH_FPS_RUN_START 3
/* Whether the interval ending at a run's `nth` frame (2 = the first
 * interval) counts toward the bar. */
bool bs_bench_fps_counts(bool frame_callback, long nth);

/*
 * Presentation feedback (pacer.h; tickets 42 and 43): what the compositor
 * says became of each swap, and a phase's summary. A frame is presented
 * (at a vblank, its counter `msc`) or discarded (replaced before it
 * reached the screen). Two frames presented in the same refresh would be
 * an extra frame on screen; a run's early swaps that KWin answers at once
 * should instead be discarded or take a refresh each. Zero copy: the
 * compositor scanned our buffer out directly instead of compositing it.
 */
enum { BS_BENCH_PRESENT_NONE, BS_BENCH_PRESENT_SHOWN, BS_BENCH_PRESENT_DISCARDED };
/* The protocol's flags (pacer.h's BS_PRESENT_*). */
#define BS_BENCH_PRESENT_VSYNC 0x1u
#define BS_BENCH_PRESENT_HW_CLOCK 0x2u
#define BS_BENCH_PRESENT_HW_COMPLETION 0x4u
#define BS_BENCH_PRESENT_ZERO_COPY 0x8u
/* "A run's start": its 2nd to this frame (as BS_BENCH_FPS_RUN_START + 1). */
#define BS_BENCH_PRESENT_RUN_START_LAST 4

typedef struct bs_bench_present {
    int phase;
    long run;          /* the frame's place in its run of back-to-back frames, 1 = the first */
    double swap_ms;    /* when it was swapped */
    double gpu_ms;     /* its GPU time, < 0 unknown */
    int state;         /* BS_BENCH_PRESENT_* */
    double time_ms;    /* presented: when, on the swap's clock; < 0 unknown */
    double refresh_ms; /* 0 unknown */
    unsigned long long msc; /* 0 none */
    unsigned flags;
} bs_bench_present;

typedef struct bs_bench_present_sum {
    long frames, presented, discarded, unanswered;
    long zero_copy, vsync, hw_clock, hw_completion; /* of the presented */
    long same_refresh;       /* presented in the refresh the frame presented before it was */
    long runs;               /* runs that started in the phase */
    long start_frames;       /* a run's 2nd to BS_BENCH_PRESENT_RUN_START_LAST frames */
    long start_discarded, start_same_refresh;
    double discarded_gpu_ms; /* GPU time spent on discarded frames */
    double start_discarded_gpu_ms;
    long msc_slots, msc_missed; /* between presented frames of one run: vblanks, and those with no new frame */
    /* Runs whose start (frames 2..BS_BENCH_PRESENT_RUN_START_LAST) has a
     * frame presented more than 1.5 refreshes after the frame before in
     * the run: a vblank visibly lost (ticket 257). */
    long start_lost_runs;
    double latency_p50_ms, latency_p95_ms; /* swap to presented */
} bs_bench_present_sum;

/* Summarises the frames of `phase` among recs[0..n) (in swap order: the
 * frame before a phase's first counts for its "same refresh"). */
void bs_bench_present_summarize(const bs_bench_present *recs, size_t n, int phase, bs_bench_present_sum *out);
/* Whether two presented frames were shown in the same refresh. */
bool bs_bench_present_same_refresh(const bs_bench_present *a, const bs_bench_present *b);

/*
 * The animating phases' frame bars (ticket 60; the lead's decision of
 * 2026-11-11, after ticket 42 and 43b's evidence).
 *
 *   - Windowed, today's bar: frame CPU+GPU p95 within half the vsync
 *     budget (CPU p95 alone without GPU timers), and missed vsyncs <= 1%.
 *   - Fullscreen: missed vsyncs <= 1%, and the swap-to-swap interval of
 *     back-to-back frames at p99 within 1.5 refresh periods (at most 1% of
 *     frames come a refresh late). The CPU+GPU p95 is information, shown
 *     beside the GPU clock it ran at. Why: fullscreen, the compositor
 *     scans our buffer out instead of compositing it, the GPU is left with
 *     our work alone, and an iGPU's governor then runs it at its floor
 *     (the dev laptop's UHD 630: 350 MHz fullscreen against ~880 windowed,
 *     for the same frames). The same work then takes 30-40% longer while
 *     the frames still arrive on time, so at 4K the p95 measured the
 *     governor rather than our cost. Whether frames arrive on time is what
 *     the viewer sees, and that is what missed vsyncs and the interval
 *     measure.
 *
 * The back-to-back frame rate bar (below) holds in both.
 */
#define BS_BENCH_MISSED_BAR_PCT 1.0
#define BS_BENCH_INTERVAL_P99_PERIODS 1.5

typedef enum bs_bench_window_mode { BS_BENCH_WINDOWED, BS_BENCH_FULLSCREEN } bs_bench_window_mode;

/* A phase is fullscreen when every frame it drew was; with any windowed
 * frame, or none drawn, it is judged as windowed (the stricter bar). */
bs_bench_window_mode bs_bench_phase_mode(long frames, long fullscreen_frames);

typedef struct bs_bench_frame_stats {
    double period_ms;       /* one refresh */
    long slots, missed;     /* vsync slots between back-to-back frames, and those missed */
    double interval_p99_ms; /* swap to swap of back-to-back frames; NAN when none */
    double cpu_gpu_p95_ms;  /* NAN without GPU timers */
    double cpu_p95_ms;      /* NAN when no frames */
} bs_bench_frame_stats;

typedef struct bs_bench_frame_verdict {
    bool cost_judged;     /* the cost bar (c+g95, or cpu95) is a bar: windowed */
    bool cost_has_gpu;    /* the cost is c+g95 (else cpu95: no GPU timers) */
    double cost_ms;
    bool cost_ok;
    bool missed_ok;
    double missed_pct;
    bool interval_judged; /* fullscreen */
    bool interval_ok;
    double interval_limit_ms;
} bs_bench_frame_verdict;

void bs_bench_frame_bars(bs_bench_window_mode mode, const bs_bench_frame_stats *s, bs_bench_frame_verdict *out);

/*
 * The GPU's clock limits (Intel's i915 or xe sysfs; bench_os.h) and the
 * opt-in capacity diagnostic, BIGSCREEN_BENCH_CAPACITY=1 (ticket 60): a
 * frame's cost at a known clock instead of the governor's choice. Only
 * root can pin the clock (the limits' files are root's), so the bench
 * doesn't: it reports whether the clock is pinned, and when it isn't,
 * the commands that pin it for this machine and that put it back.
 */
typedef struct bs_bench_gpu_clocks {
    bool known;
    const char *driver;        /* "i915" or "xe" */
    double min_mhz, max_mhz;   /* the governor's limits now */
    double floor_mhz, top_mhz; /* the hardware's (RPn, RP0) */
    char min_path[128], max_path[128]; /* the files that set the limits */
} bs_bench_gpu_clocks;

typedef enum bs_bench_pin {
    BS_BENCH_PIN_UNKNOWN, /* the clock isn't readable here */
    BS_BENCH_PIN_NONE,    /* the governor chooses, between min and max */
    BS_BENCH_PIN_TOP,     /* min = max = the top clock */
    BS_BENCH_PIN_BELOW,   /* min = max, below the top */
} bs_bench_pin;

bs_bench_pin bs_bench_clock_pin(const bs_bench_gpu_clocks *c);
/* Whether a phase's frames ran at the pinned clock: their p50 within 5% of
 * it (a power or thermal limit can still hold the GPU under its minimum). */
bool bs_bench_clock_held(double p50_mhz, double pin_mhz);
/* The shell lines that pin the clock at its top (max first), then those
 * that undo it (min first; the driver refuses min > max): back to the
 * limits as they are now, or, when already pinned, to the hardware's
 * range. Returns the length, as snprintf; "" when the clock is unknown. */
int bs_bench_pin_commands(const bs_bench_gpu_clocks *c, char *out, size_t n);

/*
 * Ticket 251: the GPU clock is read from the device that draws, never
 * another card's (on a PRIME laptop the first card with a clock file was
 * the Intel iGPU while NVIDIA drew). bench_os_linux.c gathers the facts
 * (EGL's DRM device, GL_VENDOR/GL_RENDERER, each card's PCI vendor and
 * driver); these decide.
 */
#define BS_BENCH_PCI_INTEL 0x8086u
#define BS_BENCH_PCI_AMD 0x1002u
#define BS_BENCH_PCI_NVIDIA 0x10deu
/* The PCI vendor GL_VENDOR/GL_RENDERER name (NVIDIA, AMD/ATI/Radeon,
 * Intel), or 0: a software renderer (llvmpipe), or none known. */
unsigned bs_bench_gl_pci_vendor(const char *gl_vendor, const char *gl_renderer);
/* The card that draws, of `n` (card_vendor[i]: cardi's PCI vendor, 0 none):
 * EGL's own DRM card when it named one (`egl_card` >= 0), else the only
 * card of the GL's vendor; -1 when that leaves none or more than one. */
int bs_bench_gpu_card(int egl_card, unsigned gl_vendor, const unsigned *card_vendor, int n);
/* How a card's clock is read, by its kernel driver's name. */
typedef enum bs_bench_clock_kind {
    BS_BENCH_CLOCK_NONE,   /* not readable: the report says n/a */
    BS_BENCH_CLOCK_I915,   /* cardN/gt_act_freq_mhz */
    BS_BENCH_CLOCK_XE,     /* cardN/device/tile0/gt0/freq0/act_freq */
    BS_BENCH_CLOCK_AMDGPU, /* cardN/device/pp_dpm_sclk, the line marked '*' */
    BS_BENCH_CLOCK_NVML,   /* NVIDIA's proprietary driver: NVML, loaded at run time */
} bs_bench_clock_kind;
bs_bench_clock_kind bs_bench_gpu_clock_kind(const char *driver);
/* Which NVML device is the drawing GPU (bench_nvml.h, ticket 252): the one
 * at the drawing card's PCI address when it is known (Linux), else, with
 * a GL that is NVIDIA's, NVML's only device (Windows); none otherwise
 * (two NVIDIA GPUs and no address: which draws isn't known). */
typedef enum bs_bench_nvml_pick {
    BS_BENCH_NVML_NONE, /* n/a */
    BS_BENCH_NVML_BY_BUS,
    BS_BENCH_NVML_ONLY_DEVICE,
} bs_bench_nvml_pick;
bs_bench_nvml_pick bs_bench_nvml_device(bool have_bus, unsigned gl_vendor, unsigned device_count);
/* amdgpu's pp_dpm_sclk ("0: 500Mhz\n1: 1800Mhz *\n"): the current level
 * (marked '*') in *cur, the highest in *top; false when none is marked. */
bool bs_bench_parse_dpm_sclk(const char *text, double *cur, double *top);

/*
 * A run that did not reach the script's end fails (ticket 80, US-3): the
 * loop can end early (the window closed, the session ended, SIGTERM at a
 * wrapper's timeout, the core gone), and the phases entered so far would
 * otherwise all hold.
 */
/* The failing bar's note: "stopped in home-scroll at step 12 of 340",
 * "stopped after fanart, between phases, at step 80 of 340" (`phase` the
 * phase it was in, or NULL between phases with `last` the one before, or
 * NULL), "the script never started" when steps is 0. `why`, when not NULL
 * or "", follows after ": ". */
void bs_bench_stopped_note(char *out, size_t n, const char *phase, const char *last, size_t step, size_t steps,
                           const char *why);
/* A phase the run never entered: an animating one fails (every run's
 * script has them all), the others (standby unless asked for) are absent. */
bool bs_bench_absent_phase_fails(bool animating);
/* The run passes: every bar held, the script reached its end, Home showed
 * cards, and the JSON (always asked for: BIGSCREEN_BENCH_JSON or
 * ./bigscreen-bench.json) was written (ticket 81: an older passing JSON
 * would otherwise stay at that path for whatever reads it). */
bool bs_bench_run_passes(bool bars_held, bool complete, bool gave_up, bool json_written);
/* `s` as a JSON string, quotes included: quote and backslash escaped,
 * control characters as \u00XX (ticket 81: GL_RENDERER and the video
 * backend are the driver's strings). Writes at most n bytes, always
 * terminated when n > 0; returns the length it needed, as snprintf. */
size_t bs_bench_json_escape(const char *s, char *out, size_t n);

#endif
