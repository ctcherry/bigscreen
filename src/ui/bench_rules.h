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

#endif
