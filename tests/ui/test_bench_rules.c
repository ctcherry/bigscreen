/* The idle wakeup bar's rules (src/ui/bench_rules.c; ticket 24's
 * amendment): which threads are ours, the split by module, the stored
 * baseline's parsing and the guard against the driver baseline. What the
 * real threads are called on winbox is on the hardware checklist (W13). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../test.h"
#include "ui/bench_rules.h"

static void test_our_windows_modules_are_ours_in_any_case_or_path(void)
{
    CHECK(bs_bench_module_is_ours("bigscreen.exe"));
    CHECK(bs_bench_module_is_ours("SDL3.dll"));
    CHECK(bs_bench_module_is_ours("sdl3.DLL"));
    CHECK(bs_bench_module_is_ours("libmpv-2.dll"));
    CHECK(bs_bench_module_is_ours("ucrtbase.dll")); /* _beginthreadex: our pthreads */
    CHECK(bs_bench_module_is_ours("C:\\Users\\tv\\bigscreen\\BIGSCREEN.EXE"));
    CHECK(bs_bench_module_is_ours("Z:/home/x/build-win/src/bigscreen.exe"));
}

static void test_unknown_modules_count_as_ours(void)
{
    CHECK(bs_bench_module_is_ours(""));
    CHECK(bs_bench_module_is_ours("?"));
    CHECK(bs_bench_module_is_ours(NULL));
}

static void test_driver_and_os_modules_are_not_ours(void)
{
    CHECK(!bs_bench_module_is_ours("nvoglv64.dll"));
    CHECK(!bs_bench_module_is_ours("atio6axx.dll"));
    CHECK(!bs_bench_module_is_ours("ig9icd64.dll"));
    CHECK(!bs_bench_module_is_ours("ntdll.dll"));
    CHECK(!bs_bench_module_is_ours("combase.dll"));
    CHECK(!bs_bench_module_is_ours("CRYPT32.dll"));
    CHECK(!bs_bench_module_is_ours("C:\\Windows\\System32\\ntdll.dll"));
    CHECK(!bs_bench_module_is_ours("bigscreen.exe.bak"));
    CHECK(!bs_bench_module_is_ours("SDL3.dl"));
}

static void test_mesa_queue_threads_are_drivers(void)
{
    CHECK(bs_bench_comm_is_driver("plasmash:gdrv0"));
    CHECK(bs_bench_comm_is_driver("bigscree:gdrv0"));
    CHECK(bs_bench_comm_is_driver("kwin_w:traceq0"));
    CHECK(bs_bench_comm_is_driver("kwin_wa:disk$0"));
    CHECK(bs_bench_comm_is_driver("kwin_wayla:sh0"));
    CHECK(bs_bench_comm_is_driver("bigscr:shlo12"));
    CHECK(bs_bench_comm_is_driver("llvmpipe-0"));
    CHECK(bs_bench_comm_is_driver("llvmpipe-15"));
}

static void test_our_linux_threads_are_ours(void)
{
    CHECK(!bs_bench_comm_is_driver("bigscreen"));
    CHECK(!bs_bench_comm_is_driver("padwatch"));
    CHECK(!bs_bench_comm_is_driver("SDLTimer"));
    CHECK(!bs_bench_comm_is_driver("mpv/vo"));
    CHECK(!bs_bench_comm_is_driver("art-0"));
    CHECK(!bs_bench_comm_is_driver("llvmpipe-"));
    CHECK(!bs_bench_comm_is_driver(":gdrv0"));     /* no process name */
    CHECK(!bs_bench_comm_is_driver("bigscree:gdrv")); /* no index */
    CHECK(!bs_bench_comm_is_driver("bigscree:0"));    /* no queue */
    CHECK(!bs_bench_comm_is_driver("a:B1"));
    CHECK(!bs_bench_comm_is_driver(""));
    CHECK(!bs_bench_comm_is_driver(NULL));
}

static void test_only_sdls_wayland_cursor_thread_is_exempt(void)
{
    /* SDL names it "wl_cursor_surface"; comm keeps 15 characters. */
    CHECK(bs_bench_comm_is_wayland_cursor("wl_cursor_surfa"));
    CHECK(bs_bench_comm_is_wayland_cursor("wl_cursor_surface"));
    /* Other SDL threads (and ours) still count. */
    CHECK(!bs_bench_comm_is_wayland_cursor("SDL_LibdecorNe"));
    CHECK(!bs_bench_comm_is_wayland_cursor("SDLTimer"));
    CHECK(!bs_bench_comm_is_wayland_cursor("SDL_joystick"));
    CHECK(!bs_bench_comm_is_wayland_cursor("wl_cursor"));
    CHECK(!bs_bench_comm_is_wayland_cursor("wl_cursor_surf"));
    CHECK(!bs_bench_comm_is_wayland_cursor("bigscreen"));
    CHECK(!bs_bench_comm_is_wayland_cursor("xwl_cursor_surfa"));
    CHECK(!bs_bench_comm_is_wayland_cursor(""));
    CHECK(!bs_bench_comm_is_wayland_cursor(NULL));
}

static void test_cursor_thread_is_in_neither_the_bar_nor_the_guard(void)
{
    bs_bench_split s;
    bs_bench_split_init(&s, 10.0);
    bs_bench_split_add(&s, "SDLTimer", true, 3);
    bs_bench_split_add_compositor(&s, 14); /* 1.4/s: over the bar on its own */
    bs_bench_split_add_compositor(&s, 0);
    CHECK_INT(s.ours, 3);
    CHECK_INT(s.driver, 0);
    CHECK_INT(s.compositor, 14);
    CHECK(fabs(bs_bench_split_ours_per_s(&s) - 0.3) < 1e-9);
    CHECK(bs_bench_split_ours_per_s(&s) < BS_BENCH_IDLE_WAKE_BAR_PER_S);
    CHECK(fabs(bs_bench_split_compositor_per_s(&s) - 1.4) < 1e-9);
    CHECK_INT(bs_bench_split_driver(&s).threads, 0);
    CHECK_INT(s.module_n, 0);
}

static void test_split_counts_ours_and_driver_threads_by_module(void)
{
    /* winbox on c36c5a9: two NVIDIA threads, one per GL context, and a
     * little of ours and the OS's, over 10 s. */
    bs_bench_split s;
    bs_bench_split_init(&s, 10.0);
    bs_bench_split_add(&s, "bigscreen.exe", true, 1);
    bs_bench_split_add(&s, "CRYPT32.dll", false, 1);
    bs_bench_split_add(&s, "nvoglv64.dll", false, 101);
    bs_bench_split_add(&s, "ucrtbase.dll", true, 1);
    bs_bench_split_add(&s, "nvoglv64.dll", false, 100);
    bs_bench_split_add(&s, "ntdll.dll", false, 0); /* didn't wake: not listed */
    CHECK_INT(s.ours, 2);
    CHECK_INT(s.driver, 202);
    CHECK_INT(s.driver_threads, 2);
    CHECK(fabs(bs_bench_split_ours_per_s(&s) - 0.2) < 1e-9);
    CHECK(fabs(bs_bench_split_driver_per_s(&s) - 20.2) < 1e-9);
    CHECK_INT(s.module_n, 2);
    CHECK_STR(s.modules[0].name, "nvoglv64.dll");
    CHECK_INT(s.modules[0].threads, 2);
    CHECK_INT(s.modules[0].active, 2);
    CHECK_INT(s.modules[0].n, 201);
    CHECK_STR(s.modules[1].name, "CRYPT32.dll");
    CHECK_INT(s.modules[1].active, 0);
    bs_bench_driver d = bs_bench_split_driver(&s);
    CHECK(d.known);
    CHECK_INT(d.threads, 2);
    CHECK(fabs(d.rate - 20.2) < 1e-9);
}

static void test_split_keeps_modules_most_first_and_folds_the_rest(void)
{
    bs_bench_split s;
    bs_bench_split_init(&s, 1.0);
    bs_bench_split_add(&s, "a.dll", false, 1);
    bs_bench_split_add(&s, "b.dll", false, 5);
    bs_bench_split_add(&s, "a.dll", false, 7);
    CHECK_STR(s.modules[0].name, "a.dll");
    CHECK_STR(s.modules[1].name, "b.dll");
    bs_bench_split_add(&s, "", false, 1);
    CHECK_STR(s.modules[2].name, "?");
    char name[16];
    for (int i = 0; i < BS_BENCH_MAX_MODULES + 4; i++) {
        snprintf(name, sizeof name, "m%d.dll", i);
        bs_bench_split_add(&s, name, false, 1);
    }
    CHECK_INT(s.module_n, BS_BENCH_MAX_MODULES);
    /* One "(others)", holding the least module and every one past the
     * last slot, and nothing lost; still most first. */
    int others = 0, threads = 0;
    long n = 0;
    for (int m = 0; m < s.module_n; m++) {
        others += strcmp(s.modules[m].name, "(others)") == 0;
        threads += s.modules[m].threads;
        n += s.modules[m].n;
        if (m)
            CHECK(s.modules[m - 1].n >= s.modules[m].n);
    }
    CHECK_INT(others, 1);
    CHECK_INT(threads, 4 + BS_BENCH_MAX_MODULES + 4);
    CHECK_INT(n, 14 + BS_BENCH_MAX_MODULES + 4);
    CHECK_INT(s.driver, 14 + BS_BENCH_MAX_MODULES + 4);
    CHECK_STR(s.modules[1].name, "(others)"); /* 8, after a.dll's 8 */
}

static void test_a_thread_counts_as_active_at_one_per_second(void)
{
    bs_bench_split s;
    bs_bench_split_init(&s, 3.0);
    bs_bench_split_add(&s, "x.dll", false, 2); /* 0.67/s */
    bs_bench_split_add(&s, "x.dll", false, 3); /* 1/s */
    CHECK_INT(s.driver_threads, 1);
    bs_bench_split_init(&s, 0);
    bs_bench_split_add(&s, "x.dll", false, 3);
    CHECK_INT(s.driver_threads, 0);
    CHECK(!bs_bench_split_driver(&s).known);
}

static void test_stored_baseline_parses(void)
{
    bs_bench_driver d = {0};
    CHECK(bs_bench_parse_driver_baseline("threads=1,rate=10.0", &d));
    CHECK(d.known);
    CHECK_INT(d.threads, 1);
    CHECK(fabs(d.rate - 10.0) < 1e-9);
    CHECK(bs_bench_parse_driver_baseline(" rate = 0.5 , threads = 0 ", &d));
    CHECK_INT(d.threads, 0);
    CHECK(fabs(d.rate - 0.5) < 1e-9);
}

static void test_bad_stored_baselines_are_refused(void)
{
    bs_bench_driver d = {.known = false, .threads = 7};
    CHECK(!bs_bench_parse_driver_baseline(NULL, &d));
    CHECK(!bs_bench_parse_driver_baseline("", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads=1", &d));
    CHECK(!bs_bench_parse_driver_baseline("rate=10", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads=x,rate=10", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads=1,rate=", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads=-1,rate=10", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads=1,rate=-2", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads=1;rate=10", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads=1,rate=10,cores=4", &d));
    CHECK(!bs_bench_parse_driver_baseline("threads 1,rate=10", &d));
    CHECK(!d.known);
    CHECK_INT(d.threads, 7);
}

static void test_rate_limit_is_a_quarter_over_plus_one(void)
{
    CHECK(fabs(bs_bench_driver_rate_limit(0) - 1.0) < 1e-9);
    CHECK(fabs(bs_bench_driver_rate_limit(10.0) - 13.5) < 1e-9);
}

static void test_guard(void)
{
    bs_bench_driver base = {.known = true, .threads = 1, .rate = 10.0};
    /* One context parked: what the plain window does. */
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 1, 10.3}, base), BS_BENCH_GUARD_PASS);
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 0, 0.1}, base), BS_BENCH_GUARD_PASS);
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 1, 13.5}, base), BS_BENCH_GUARD_PASS);
    /* The upload context left alive: a second NVIDIA thread. */
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 2, 20.2}, base), BS_BENCH_GUARD_MORE_THREADS);
    /* Our design making the driver's thread busier. */
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 1, 13.6}, base), BS_BENCH_GUARD_HIGHER_RATE);
    /* Linux on Mesa: nothing on either side. */
    bs_bench_driver none = {.known = true, .threads = 0, .rate = 0};
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 0, 0.9}, none), BS_BENCH_GUARD_PASS);
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 0, 1.1}, none), BS_BENCH_GUARD_HIGHER_RATE);
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 1, 1.0}, none), BS_BENCH_GUARD_MORE_THREADS);
    /* Unknown on either side. */
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){true, 5, 50}, (bs_bench_driver){0}), BS_BENCH_GUARD_UNKNOWN);
    CHECK_INT(bs_bench_driver_guard((bs_bench_driver){0}, base), BS_BENCH_GUARD_UNKNOWN);
}

static void test_frame_rate_skips_a_runs_start_only_with_the_frame_callback(void)
{
    /* A run's first frame has no interval. */
    CHECK(!bs_bench_fps_counts(true, 1));
    CHECK(!bs_bench_fps_counts(false, 1));
    /* Frame callback: the first three intervals are the run's start. */
    CHECK(!bs_bench_fps_counts(true, 2));
    CHECK(!bs_bench_fps_counts(true, 3));
    CHECK(!bs_bench_fps_counts(true, 4));
    CHECK(bs_bench_fps_counts(true, 5));
    CHECK(bs_bench_fps_counts(true, 500));
    /* Swap interval 1: every interval counts (DwmFlush's check). */
    CHECK(bs_bench_fps_counts(false, 2));
    CHECK(bs_bench_fps_counts(false, 3));
    CHECK(bs_bench_fps_counts(false, 500));
}

/* Ticket 257: run-start misses apart from the steady state (information;
 * `missed` still counts them all). */
static void test_run_start_misses_are_counted_apart(void)
{
    double p = 1000.0 / 60;
    bs_bench_frames f = {0};
    /* Run 1, linuxbox's start: frame 2 early, frame 3 late (one miss), then on time. */
    bs_bench_frames_add(&f, p, 6.5, 2, true);
    bs_bench_frames_add(&f, p, 27, 3, true);
    for (long k = 4; k <= 8; k++)
        bs_bench_frames_add(&f, p, p, k, true);
    CHECK_INT(f.runs, 1);
    CHECK_INT(f.missed, 1);
    CHECK_INT(f.start_missed, 1);
    CHECK_INT(f.runs_start_missed, 1);
    CHECK_INT(f.start_slots, 1 + 2 + 1); /* frames 2, 3 (27 ms: 2 slots), 4 */
    /* A steady-state miss later in run 1: counted, not at a start. */
    bs_bench_frames_add(&f, p, 2.1 * p, 9, true);
    CHECK_INT(f.missed, 2);
    CHECK_INT(f.start_missed, 1);
    /* A sleep, then run 2: two misses at its start, one run counted. */
    bs_bench_frames_add(&f, p, 2.1 * p, 2, true);
    bs_bench_frames_add(&f, p, 3.2 * p, 4, true);
    bs_bench_frames_add(&f, p, p, 5, true);
    CHECK_INT(f.runs, 2);
    CHECK_INT(f.missed, 2 + 1 + 2);
    CHECK_INT(f.start_missed, 1 + 1 + 2);
    CHECK_INT(f.runs_start_missed, 2);
    /* Run 3, clean: a run, no start miss. */
    bs_bench_frames_add(&f, p, p, 2, true);
    bs_bench_frames_add(&f, p, p, 3, true);
    CHECK_INT(f.runs, 3);
    CHECK_INT(f.runs_start_missed, 2);
    CHECK(!bs_bench_run_start(1) && bs_bench_run_start(2) && bs_bench_run_start(4) && !bs_bench_run_start(5));
    CHECK(!bs_bench_run_start(0)); /* the frames back's accounting passes no run place */
    bs_bench_frames_free(&f);

    /* Presentation: a run whose 3rd frame is shown 2.3 refreshes after
     * its 1st (a lost vblank at the start), and one on time. */
    const bs_bench_present r[] = {
        {1, 1, 0, 2, BS_BENCH_PRESENT_SHOWN, 10, 16.7, 100, BS_BENCH_PRESENT_VSYNC},
        {1, 2, 6, 2, BS_BENCH_PRESENT_DISCARDED, -1, 0, 0, 0},
        {1, 3, 33, 2, BS_BENCH_PRESENT_SHOWN, 48.4, 16.7, 102, BS_BENCH_PRESENT_VSYNC},
        {1, 4, 50, 2, BS_BENCH_PRESENT_SHOWN, 65.1, 16.7, 103, BS_BENCH_PRESENT_VSYNC},
        {1, 1, 500, 2, BS_BENCH_PRESENT_SHOWN, 510, 16.7, 130, BS_BENCH_PRESENT_VSYNC},
        {1, 2, 516, 2, BS_BENCH_PRESENT_SHOWN, 526.7, 16.7, 131, BS_BENCH_PRESENT_VSYNC},
        {1, 3, 533, 2, BS_BENCH_PRESENT_SHOWN, 543.4, 16.7, 132, BS_BENCH_PRESENT_VSYNC},
    };
    bs_bench_present_sum s;
    bs_bench_present_summarize(r, sizeof r / sizeof r[0], 1, &s);
    CHECK_INT(s.runs, 2);
    CHECK_INT(s.start_lost_runs, 1);
}

static void test_presentation_summary(void)
{
    /* Phase 1, one run of 5 then a run of 2. KWin answers the run's first
     * callbacks at once: frame 2 replaces frame 1 (discarded), 3 shows at
     * the next vblank; frame 5 is a vblank late. Phase 0's last frame
     * shares a vblank with phase 1's first (an extra frame). */
    const bs_bench_present r[] = {
        {0, 9, 0, 2, BS_BENCH_PRESENT_SHOWN, 10, 16.7, 100, BS_BENCH_PRESENT_VSYNC},
        {1, 1, 1, 3, BS_BENCH_PRESENT_SHOWN, 11, 16.7, 100, BS_BENCH_PRESENT_VSYNC | BS_BENCH_PRESENT_ZERO_COPY},
        {1, 2, 2, 4, BS_BENCH_PRESENT_DISCARDED, -1, 0, 0, 0},
        {1, 3, 4, 5, BS_BENCH_PRESENT_SHOWN, 30, 16.7, 101, BS_BENCH_PRESENT_VSYNC | BS_BENCH_PRESENT_ZERO_COPY},
        {1, 4, 20, 2, BS_BENCH_PRESENT_SHOWN, 40, 16.7, 102, BS_BENCH_PRESENT_VSYNC},
        {1, 5, 37, 2, BS_BENCH_PRESENT_SHOWN, 70, 16.7, 104, BS_BENCH_PRESENT_VSYNC},
        {1, 1, 500, 2, BS_BENCH_PRESENT_SHOWN, 520, 16.7, 130, BS_BENCH_PRESENT_VSYNC},
        {1, 2, 510, 2, BS_BENCH_PRESENT_NONE, -1, 0, 0, 0},
    };
    bs_bench_present_sum s;
    bs_bench_present_summarize(r, sizeof r / sizeof r[0], 1, &s);
    CHECK(s.frames == 7);
    CHECK(s.presented == 5);
    CHECK(s.discarded == 1);
    CHECK(s.unanswered == 1);
    CHECK(s.zero_copy == 2);
    CHECK(s.vsync == 5);
    CHECK(s.same_refresh == 1); /* phase 1's first, with phase 0's last */
    CHECK(s.start_same_refresh == 0);
    CHECK(s.runs == 2);
    CHECK(s.start_frames == 4); /* run frames 2, 3, 4 and the second run's 2 */
    CHECK(s.start_discarded == 1);
    CHECK(s.discarded_gpu_ms == 4);
    CHECK(s.start_discarded_gpu_ms == 4);
    /* 100 -> 101 (over the discarded one), 101 -> 102, 102 -> 104. */
    CHECK(s.msc_slots == 4);
    CHECK(s.msc_missed == 1);
    CHECK(s.start_lost_runs == 0); /* frame 5's late vblank is past the run's start */
    CHECK(s.latency_p50_ms == 20); /* 10, 26, 20, 33, 20 */
    /* Without a counter, by time: under half a period apart is the same refresh. */
    bs_bench_present a = {.state = BS_BENCH_PRESENT_SHOWN, .time_ms = 100, .refresh_ms = 16.7};
    bs_bench_present b = a;
    b.time_ms = 105;
    CHECK(bs_bench_present_same_refresh(&a, &b));
    b.time_ms = 116.7;
    CHECK(!bs_bench_present_same_refresh(&a, &b));
}

/* Ticket 60: a phase is fullscreen only when every frame it drew was. */
static void test_a_phase_is_fullscreen_only_when_every_frame_was(void)
{
    CHECK_INT(bs_bench_phase_mode(100, 100), BS_BENCH_FULLSCREEN);
    CHECK_INT(bs_bench_phase_mode(100, 99), BS_BENCH_WINDOWED);
    CHECK_INT(bs_bench_phase_mode(100, 0), BS_BENCH_WINDOWED);
    CHECK_INT(bs_bench_phase_mode(0, 0), BS_BENCH_WINDOWED);
}

/* 60 Hz; linuxbox's 4K home-scroll (ticket 42): c+g95 11.06 ms, missed
 * 0.33%, every interval on the beat. */
static bs_bench_frame_stats linuxbox_4k(void)
{
    return (bs_bench_frame_stats){.period_ms = 1000.0 / 60, .slots = 900, .missed = 3, .interval_p99_ms = 16.9,
                                  .cpu_gpu_p95_ms = 11.06, .cpu_p95_ms = 1.40};
}

static void test_windowed_keeps_the_cost_bar(void)
{
    bs_bench_frame_stats s = linuxbox_4k();
    bs_bench_frame_verdict v;
    bs_bench_frame_bars(BS_BENCH_WINDOWED, &s, &v);
    CHECK(v.cost_judged);
    CHECK(v.cost_has_gpu);
    CHECK(v.cost_ms == 11.06);
    CHECK(!v.cost_ok); /* over 8.33 */
    CHECK(v.missed_ok);
    CHECK(!v.interval_judged);
    s.cpu_gpu_p95_ms = 8.33;
    bs_bench_frame_bars(BS_BENCH_WINDOWED, &s, &v);
    CHECK(v.cost_ok); /* at the limit holds */
    s.cpu_gpu_p95_ms = 8.34;
    bs_bench_frame_bars(BS_BENCH_WINDOWED, &s, &v);
    CHECK(!v.cost_ok);
    /* No GPU timers: the CPU p95 is the cost. */
    s.cpu_gpu_p95_ms = NAN;
    bs_bench_frame_bars(BS_BENCH_WINDOWED, &s, &v);
    CHECK(v.cost_judged);
    CHECK(!v.cost_has_gpu);
    CHECK(v.cost_ms == 1.40);
    CHECK(v.cost_ok);
}

static void test_fullscreen_judges_misses_and_the_interval_not_the_cost(void)
{
    bs_bench_frame_stats s = linuxbox_4k();
    bs_bench_frame_verdict v;
    bs_bench_frame_bars(BS_BENCH_FULLSCREEN, &s, &v);
    CHECK(!v.cost_judged); /* 11.06 ms is information */
    CHECK(!v.cost_ok);     /* still said: over half the budget */
    CHECK(v.missed_ok);
    CHECK(v.interval_judged);
    CHECK(v.interval_limit_ms == 1.5 * (1000.0 / 60));
    CHECK(v.interval_ok);
    /* The interval: at 1.5 refreshes holds, past it fails. */
    s.interval_p99_ms = 25.0;
    bs_bench_frame_bars(BS_BENCH_FULLSCREEN, &s, &v);
    CHECK(v.interval_ok);
    s.interval_p99_ms = 25.1;
    bs_bench_frame_bars(BS_BENCH_FULLSCREEN, &s, &v);
    CHECK(!v.interval_ok);
    /* Misses: 1% holds, more fails, in either mode. */
    s = linuxbox_4k();
    s.missed = 9;
    bs_bench_frame_bars(BS_BENCH_FULLSCREEN, &s, &v);
    CHECK(v.missed_ok);
    s.missed = 10;
    bs_bench_frame_bars(BS_BENCH_FULLSCREEN, &s, &v);
    CHECK(!v.missed_ok);
    bs_bench_frame_bars(BS_BENCH_WINDOWED, &s, &v);
    CHECK(!v.missed_ok);
    /* No back-to-back frames: neither bar can hold. */
    s = linuxbox_4k();
    s.slots = 0;
    s.missed = 0;
    s.interval_p99_ms = NAN;
    bs_bench_frame_bars(BS_BENCH_FULLSCREEN, &s, &v);
    CHECK(!v.missed_ok);
    CHECK(!v.interval_ok);
}

static bs_bench_gpu_clocks uhd630(double min, double max)
{
    bs_bench_gpu_clocks c = {.known = true, .driver = "i915", .min_mhz = min, .max_mhz = max, .floor_mhz = 350,
                             .top_mhz = 1150};
    snprintf(c.min_path, sizeof c.min_path, "/sys/class/drm/card1/gt_min_freq_mhz");
    snprintf(c.max_path, sizeof c.max_path, "/sys/class/drm/card1/gt_max_freq_mhz");
    return c;
}

static void test_the_clock_pin(void)
{
    bs_bench_gpu_clocks c = uhd630(350, 1150);
    CHECK_INT(bs_bench_clock_pin(&c), BS_BENCH_PIN_NONE);
    c = uhd630(1150, 1150);
    CHECK_INT(bs_bench_clock_pin(&c), BS_BENCH_PIN_TOP);
    c = uhd630(700, 700);
    CHECK_INT(bs_bench_clock_pin(&c), BS_BENCH_PIN_BELOW);
    c = uhd630(700, 1150);
    CHECK_INT(bs_bench_clock_pin(&c), BS_BENCH_PIN_NONE);
    c.known = false;
    CHECK_INT(bs_bench_clock_pin(&c), BS_BENCH_PIN_UNKNOWN);
    bs_bench_gpu_clocks none = {0}; /* Windows */
    CHECK_INT(bs_bench_clock_pin(&none), BS_BENCH_PIN_UNKNOWN);
    /* Held: the frames' p50 within 5% of the pin. */
    CHECK(bs_bench_clock_held(1150, 1150));
    CHECK(bs_bench_clock_held(1100, 1150));
    CHECK(!bs_bench_clock_held(1050, 1150));
    CHECK(!bs_bench_clock_held(1150, 0));
}

static void test_pin_commands_pin_max_first_and_undo_min_first(void)
{
    char out[1024];
    bs_bench_gpu_clocks c = uhd630(350, 1150);
    int n = bs_bench_pin_commands(&c, out, sizeof out);
    CHECK_INT(n, (int)strlen(out));
    CHECK_STR(out, "# pin at the top clock (max first: the driver refuses min > max)\n"
                   "echo 1150 | sudo tee /sys/class/drm/card1/gt_max_freq_mhz\n"
                   "echo 1150 | sudo tee /sys/class/drm/card1/gt_min_freq_mhz\n"
                   "# undo: the limits as they are now (min first; a reboot also undoes it)\n"
                   "echo 350 | sudo tee /sys/class/drm/card1/gt_min_freq_mhz\n"
                   "echo 1150 | sudo tee /sys/class/drm/card1/gt_max_freq_mhz\n");
    /* Someone's lower limits are what undo puts back. */
    c = uhd630(500, 1000);
    bs_bench_pin_commands(&c, out, sizeof out);
    CHECK_CONTAINS(out, "the limits as they are now (min first; a reboot also undoes it)\n"
                        "echo 500 | sudo tee /sys/class/drm/card1/gt_min_freq_mhz\n"
                        "echo 1000 | sudo tee /sys/class/drm/card1/gt_max_freq_mhz\n");
    /* Already pinned: undo goes back to the hardware's range. */
    c = uhd630(1150, 1150);
    bs_bench_pin_commands(&c, out, sizeof out);
    CHECK_CONTAINS(out, "# undo: the hardware's range (min first; a reboot also undoes it)\n"
                        "echo 350 | sudo tee /sys/class/drm/card1/gt_min_freq_mhz\n"
                        "echo 1150 | sudo tee /sys/class/drm/card1/gt_max_freq_mhz\n");
    /* Unknown: nothing. Too small a buffer: cut, but the length is whole. */
    bs_bench_gpu_clocks none = {0};
    CHECK_INT(bs_bench_pin_commands(&none, out, sizeof out), 0);
    CHECK_STR(out, "");
    c = uhd630(350, 1150);
    char small[16];
    CHECK_INT(bs_bench_pin_commands(&c, small, sizeof small), n);
    CHECK_INT((int)strlen(small), 15);
}

/* Ticket 80 (US-3): a run that stops early names where, and fails. */
static void test_a_run_that_stops_early_says_where(void)
{
    char note[160];
    bs_bench_stopped_note(note, sizeof note, "home-scroll", "idle", 12, 340, NULL);
    CHECK_STR(note, "stopped in home-scroll at step 12 of 340");
    bs_bench_stopped_note(note, sizeof note, NULL, "home-fanart", 80, 340, "");
    CHECK_STR(note, "stopped after home-fanart, between phases, at step 80 of 340");
    bs_bench_stopped_note(note, sizeof note, NULL, NULL, 0, 0, NULL);
    CHECK_STR(note, "the script never started");
    bs_bench_stopped_note(note, sizeof note, "pages", "pages", 200, 340, "expected a Movie page");
    CHECK_STR(note, "stopped in pages at step 200 of 340: expected a Movie page");
    char tiny[12];
    bs_bench_stopped_note(tiny, sizeof tiny, "pages", NULL, 1, 2, "why");
    CHECK_INT((int)strlen(tiny), 11);
}

static void test_a_run_passes_only_when_complete(void)
{
    CHECK(bs_bench_run_passes(true, true, false, true));
    CHECK(!bs_bench_run_passes(true, false, false, true)); /* stopped early: the bars held, the run didn't */
    CHECK(!bs_bench_run_passes(false, true, false, true));
    CHECK(!bs_bench_run_passes(true, true, true, true));
    CHECK(bs_bench_absent_phase_fails(true));   /* an animating phase that never ran */
    CHECK(!bs_bench_absent_phase_fails(false)); /* standby, not asked for */
}

/* Ticket 81 (US-18): the driver's strings are escaped, and a JSON that
 * couldn't be written fails the run. */
static void test_json_strings_are_escaped(void)
{
    char out[64];
    CHECK_INT((int)bs_bench_json_escape("Mesa \"Intel\" C:\\x", out, sizeof out), 22);
    CHECK_STR(out, "\"Mesa \\\"Intel\\\" C:\\\\x\"");
    bs_bench_json_escape("a\tb\n", out, sizeof out);
    CHECK_STR(out, "\"a\\u0009b\\u000a\"");
    bs_bench_json_escape("", out, sizeof out);
    CHECK_STR(out, "\"\"");
    bs_bench_json_escape(NULL, out, sizeof out);
    CHECK_STR(out, "\"\"");
    char tiny[5];
    CHECK_INT((int)bs_bench_json_escape("abcdef", tiny, sizeof tiny), 8); /* what it needed */
    CHECK_STR(tiny, "\"abc");
}

static void test_a_json_not_written_fails_the_run(void)
{
    CHECK(!bs_bench_run_passes(true, true, false, false));
}

/* Ticket 83 (US-11): threads that start or end count as wakeups, and the
 * idle phase's process CPU is a bar. */
static void test_threads_that_start_or_end_count_as_wakeups(void)
{
    const bs_bench_switches before[] = {{1, 100}, {2, 50}, {3, 7}};
    const bs_bench_switches after[] = {{1, 103}, {2, 50}, {4, 0}, {5, 9}};
    CHECK_INT(bs_bench_thread_wakes(before, 3, &after[0]), 3);
    CHECK_INT(bs_bench_thread_wakes(before, 3, &after[1]), 0);
    CHECK_INT(bs_bench_thread_wakes(before, 3, &after[2]), 1); /* new, never blocked (a spinner): still a wakeup */
    CHECK_INT(bs_bench_thread_wakes(before, 3, &after[3]), 9); /* new: all of its count */
    CHECK_INT(bs_bench_threads_gone(before, 3, after, 4), 1);  /* thread 3 ended */
    CHECK_INT(bs_bench_threads_gone(before, 3, before, 3), 0);
    CHECK_INT(bs_bench_threads_gone(before, 3, after, 0), 3);
}

static void test_idle_process_cpu_is_judged_under_one_percent(void)
{
    CHECK(bs_bench_cpu_pct(50, 10000) == 0.5);
    CHECK(bs_bench_cpu_pct(10000, 10000) == 100); /* a spinning thread: a whole core */
    CHECK(bs_bench_cpu_pct(5, 0) == 0);
    CHECK(bs_bench_idle_cpu_ok(0.5));
    CHECK(!bs_bench_idle_cpu_ok(1.0));
    CHECK(!bs_bench_idle_cpu_ok(100));
}

/* Ticket 84 (US-12): the frames back from playback are judged on their
 * own, so a hitch there can't hide among the playback screen's frames. */
static void test_an_interval_misses_vsyncs_past_one_and_a_half_periods(void)
{
    double p = 1000.0 / 60;
    CHECK_INT(bs_bench_interval_missed(p, p), 0);
    CHECK_INT(bs_bench_interval_missed(1.49 * p, p), 0);
    CHECK_INT(bs_bench_interval_missed(1.6 * p, p), 1);  /* one late frame */
    CHECK_INT(bs_bench_interval_missed(2.0 * p, p), 1);
    CHECK_INT(bs_bench_interval_missed(4.2 * p, p), 3);  /* a stall of several periods */
    CHECK_INT(bs_bench_interval_missed(50, 0), 0);
}

/* A run of frames back: a sleep, then `n` intervals (run places 2..). */
static bs_bench_back back_run(const double *iv, int n, bool frame_callback)
{
    double p = 1000.0 / 60;
    bs_bench_back b = {0};
    bs_bench_back_add(&b, -1, p, 1, frame_callback);
    for (int i = 0; i < n; i++)
        bs_bench_back_add(&b, iv[i], p, i + 2, frame_callback);
    bs_bench_back_end(&b);
    return b;
}

/* Ticket 167: with the frame callback, a run's first two intervals are one
 * span (linuxbox's KWin: frame 2 answered 6.5 ms after frame 1, frame 3
 * 27 ms later); a stall at the start, or later in the run, still fails. */
static void test_a_runs_start_is_judged_as_one_span_with_the_frame_callback(void)
{
    double p = 1000.0 / 60;
    double linuxbox[] = {6.5, 27, p, p, p, p};
    bs_bench_back b = back_run(linuxbox, 6, true);
    CHECK_INT(b.fr.intervals, 6);
    CHECK_INT(b.fr.missed, 0);
    CHECK_INT(b.fr.slots, 6); /* the span's 2, then 4 */
    CHECK(b.longest_ms == 27);
    CHECK(bs_bench_back_judge(&b, 3) == BS_BENCH_BACK_PASS);
    bs_bench_frames_free(&b.fr);

    double stall[] = {6.5, 45, p, p};
    b = back_run(stall, 4, true);
    CHECK_INT(b.fr.missed, 1); /* 51.5 ms: 3 slots */
    CHECK(bs_bench_back_judge(&b, 3) == BS_BENCH_BACK_FAIL);
    bs_bench_frames_free(&b.fr);

    double stall2[] = {16.7, 50, p};
    b = back_run(stall2, 3, true);
    CHECK_INT(b.fr.missed, 2); /* 66.7 ms: 4 slots */
    CHECK(bs_bench_back_judge(&b, 3) == BS_BENCH_BACK_FAIL);
    bs_bench_frames_free(&b.fr);

    double late[] = {6.5, 27, p, 2.1 * p, p};
    b = back_run(late, 5, true);
    CHECK_INT(b.fr.missed, 1); /* the late frame at run place 5 */
    CHECK(bs_bench_back_judge(&b, 3) == BS_BENCH_BACK_FAIL);
    bs_bench_frames_free(&b.fr);

    /* A run of one interval: judged on its own at the window's end. */
    double one[] = {2.1 * p};
    b = back_run(one, 1, true);
    CHECK_INT(b.fr.intervals, 1);
    CHECK_INT(b.fr.missed, 1);
    bs_bench_frames_free(&b.fr);

    /* A sleep between the run's 2nd and 3rd frames: the 2nd's interval on its own. */
    b = (bs_bench_back){0};
    bs_bench_back_add(&b, -1, p, 1, true);
    bs_bench_back_add(&b, 2.1 * p, p, 2, true);
    bs_bench_back_add(&b, -1, p, 1, true);
    CHECK_INT(b.fr.intervals, 1);
    CHECK_INT(b.fr.missed, 1);
    bs_bench_frames_free(&b.fr);

    /* Without the frame callback (swap interval 1): every interval on its own, as before. */
    b = back_run(linuxbox, 6, false);
    CHECK_INT(b.fr.missed, 1); /* 27 ms > 1.5 periods */
    CHECK(bs_bench_back_judge(&b, 3) == BS_BENCH_BACK_FAIL);
    bs_bench_frames_free(&b.fr);
}

/* Ticket 256: idle waits for the Artwork Pipeline to go quiet, up to the
 * cap; its bars are skipped only when images were made during it. */
static void test_idle_waits_for_artwork_up_to_the_cap(void)
{
    CHECK(bs_bench_art_gate_for(false, true, 0) == BS_BENCH_ART_GO); /* no pipeline to ask */
    CHECK(bs_bench_art_gate_for(true, false, 0) == BS_BENCH_ART_GO);
    CHECK(bs_bench_art_gate_for(true, false, 1e6) == BS_BENCH_ART_GO);
    CHECK(bs_bench_art_gate_for(true, true, 0) == BS_BENCH_ART_WAIT);
    CHECK(bs_bench_art_gate_for(true, true, BS_BENCH_ART_WAIT_CAP_MS - 1) == BS_BENCH_ART_WAIT);
    CHECK(bs_bench_art_gate_for(true, true, BS_BENCH_ART_WAIT_CAP_MS) == BS_BENCH_ART_GO_BUSY);
    CHECK(BS_BENCH_ART_WAIT_CAP_MS == 60000.0);
    CHECK(!bs_bench_idle_art_busy(0)); /* artwork quiet: idle's bars are judged */
    CHECK(bs_bench_idle_art_busy(1));
    CHECK(bs_bench_idle_art_busy(133)); /* winbox's rc.3 run 1 */
}

static void test_one_late_frame_back_fails_however_many_frames_were_fine(void)
{
    double p = 1000.0 / 60;
    bs_bench_back b = {0};
    bs_bench_back_add(&b, -1, p, 1, false); /* after a sleep: not judged */
    for (int i = 0; i < 59; i++)
        bs_bench_back_add(&b, p, p, i + 2, false);
    CHECK_INT(b.frames, 60);
    CHECK_INT(b.fr.intervals, 59);
    CHECK(bs_bench_back_judge(&b, 3) == BS_BENCH_BACK_PASS);
    bs_bench_back_add(&b, 2.1 * p, p, 61, false);
    CHECK_INT(b.fr.missed, 1);
    CHECK(b.longest_ms == 2.1 * p);
    CHECK(bs_bench_back_judge(&b, 3) == BS_BENCH_BACK_FAIL); /* 1 of ~1,000 slots would have passed the 1% bar */
    CHECK(bs_bench_back_judge(&b, 0) == BS_BENCH_BACK_SKIP); /* the playback screen never came up */
    bs_bench_back none = {.frames = 4};
    CHECK(bs_bench_back_judge(&none, 3) == BS_BENCH_BACK_SKIP);
    bs_bench_frames_free(&b.fr);
}

/* Ticket 85 (US-4): the script checks the Screen Model where it matters. */
static bs_model_screen t_screens[2];
static bs_model_section t_sections[3];
static bs_model_item t_items[3][28];
static bs_model_section t_over[1];
static bs_model_item t_over_items[2];

static bs_screen_model a_model(bs_screen_kind content)
{
    memset(t_screens, 0, sizeof t_screens);
    memset(t_sections, 0, sizeof t_sections);
    memset(t_items, 0, sizeof t_items);
    t_screens[0].kind = content;
    for (int i = 0; i < 3; i++)
        t_sections[i].items = t_items[i];
    bs_screen_model m = {.screens = t_screens, .screen_count = 1, .content_screen = 0, .sections = t_sections,
                         .focus = {-1, -1}};
    m.rail.focus_entry = -1;
    return m;
}

/* The Movies grid: its sort and filter header, the grid, the letter strip. */
static bs_screen_model a_grid(bool strip)
{
    bs_screen_model m = a_model(BS_SCREEN_movies_grid);
    t_sections[0].kind = BS_SECTION_BUTTONS;
    t_sections[0].item_count = 2;
    t_items[0][0].lines[0] = (char *)"Sort";
    t_sections[1].kind = BS_SECTION_GRID;
    t_sections[1].columns = 7;
    t_sections[1].item_count = 20;
    for (int i = 0; i < 20; i++)
        t_items[1][i].subject.kind = BS_SUBJECT_MOVIE;
    t_sections[2].kind = BS_SECTION_LETTER_STRIP;
    t_sections[2].item_count = 27;
    m.section_count = strip ? 3 : 2;
    m.focus = (bs_focus){1, 9};
    return m;
}

/* Home with rows of these lengths (up to 3), focus on the first row's
 * first card. */
static bs_screen_model a_home(int a, int b, int c)
{
    bs_screen_model m = a_model(BS_SCREEN_home);
    int len[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        t_sections[i].kind = BS_SECTION_ROW;
        t_sections[i].item_count = (size_t)len[i];
        if (len[i])
            m.section_count = (size_t)i + 1;
    }
    m.focus = (bs_focus){0, 0};
    return m;
}

/* Ticket 161: home-scroll runs on the first row long enough to scroll
 * (winbox: Continue Watching had one card), Down from where focus is. */
static void test_home_scroll_takes_the_first_row_long_enough(void)
{
    bs_screen_model m = a_home(1, 15, 20);
    CHECK_INT(bs_bench_scroll_row(&m), 1);
    CHECK_INT(bs_bench_downs_to_row(&m, 1), 1);
    m = a_home(BS_BENCH_SCROLL_ROW_MIN, 20, 0);
    CHECK_INT(bs_bench_scroll_row(&m), 0); /* the first, not the longest */
    CHECK_INT(bs_bench_downs_to_row(&m, 0), 0);
    m = a_home(1, BS_BENCH_SCROLL_ROW_MIN - 1, 3);
    CHECK_INT(bs_bench_scroll_row(&m), -1); /* none: the phase is skipped */
    CHECK_INT(bs_bench_downs_to_row(&m, -1), -1);
    m = a_home(3, 2, BS_BENCH_SCROLL_ROW_MIN);
    CHECK_INT(bs_bench_scroll_row(&m), 2);
    CHECK_INT(bs_bench_downs_to_row(&m, 2), 2);
    m.focus = (bs_focus){1, 1};
    CHECK_INT(bs_bench_downs_to_row(&m, 2), 1);
    m.focus = (bs_focus){2, 0};
    CHECK_INT(bs_bench_downs_to_row(&m, 1), -1); /* above focus: never Up */
    /* Only rows count: a grid of 28 isn't one. */
    m = a_home(1, 1, 1);
    t_sections[1].kind = BS_SECTION_GRID;
    t_sections[1].item_count = 28;
    CHECK_INT(bs_bench_scroll_row(&m), -1);
    /* Focus not on a row: no Downs to send. */
    m = a_home(1, 15, 0);
    m.rail.focused = true;
    CHECK_INT(bs_bench_downs_to_row(&m, 1), -1);
    m = a_home(1, 15, 0);
    m.focus = (bs_focus){-1, -1};
    CHECK_INT(bs_bench_downs_to_row(&m, 1), -1);
    m = a_home(1, 15, 0);
    m.overlay.active = true;
    CHECK_INT(bs_bench_downs_to_row(&m, 1), -1);
    m = a_home(0, 0, 0);
    CHECK_INT(bs_bench_scroll_row(&m), -1);
}

/* Ticket 191: on a small catalog the Up hold is let go at the grid's top
 * row, the preamble reaches the strip from the header or any poster, and
 * the way to pages ends on a full row's first column. a_grid: header,
 * 20 posters in rows of 7 (the last row short, 6), letter strip. */
static void test_the_grid_steps_hold_on_a_small_catalog(void)
{
    bs_screen_model m = a_grid(true);
    bs_action a = BS_ACTION_SELECT;
    m.focus = (bs_focus){1, 9}; /* row 1 */
    CHECK(!bs_bench_hold_up_done(&m));
    CHECK(!bs_bench_held_done(&m, BS_ACTION_UP));
    m.focus = (bs_focus){1, 6}; /* the top row */
    CHECK(bs_bench_hold_up_done(&m));
    CHECK(bs_bench_held_done(&m, BS_ACTION_UP));
    CHECK(!bs_bench_held_done(&m, BS_ACTION_DOWN)); /* other holds run their time */
    m.focus = (bs_focus){0, 1}; /* the header */
    CHECK(bs_bench_hold_up_done(&m));
    CHECK(bs_bench_to_strip_move(&m, &a) && a == BS_ACTION_DOWN);
    m.focus = (bs_focus){1, 15};
    CHECK(bs_bench_to_strip_move(&m, &a) && a == BS_ACTION_RIGHT);
    m.focus = (bs_focus){2, 13}; /* on the strip */
    CHECK(!bs_bench_to_strip_move(&m, &a));
    CHECK(bs_bench_hold_up_done(&m));
    m.rail.focused = true;
    CHECK(!bs_bench_to_strip_move(&m, &a));
    m = a_grid(true);
    m.focus = (bs_focus){1, 16}; /* the short last row (14..19) */
    CHECK(bs_bench_to_column0_move(&m, &a) && a == BS_ACTION_UP);
    m.focus = (bs_focus){1, 9};
    CHECK(bs_bench_to_column0_move(&m, &a) && a == BS_ACTION_LEFT);
    m.focus = (bs_focus){1, 7};
    CHECK(!bs_bench_to_column0_move(&m, &a));
    m.focus = (bs_focus){1, 0};
    CHECK(!bs_bench_to_column0_move(&m, &a));
    t_sections[1].item_count = 21; /* the last row full */
    m.focus = (bs_focus){1, 14};
    CHECK(!bs_bench_to_column0_move(&m, &a));
    t_sections[1].item_count = 5; /* one short row: Left only */
    m.focus = (bs_focus){1, 3};
    CHECK(bs_bench_to_column0_move(&m, &a) && a == BS_ACTION_LEFT);
}

static void test_the_grid_check_wants_a_movie_focused_with_the_strip_there(void)
{
    char saw[160];
    bs_screen_model m = a_grid(true);
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_GRID, saw, sizeof saw));
    m.focus = (bs_focus){0, 0}; /* the reviewer's case: Up past the top row reaches Sort */
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_GRID, saw, sizeof saw));
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_GRID_SCREEN, saw, sizeof saw)); /* before standby, hidden */
    CHECK_STR(saw, "saw movies_grid, focus 0/0 \"Sort\"");
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_STRIP_TOP, NULL, 0)); /* so no Select there */
    m = a_grid(false); /* sorted otherwise: no strip */
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_GRID, saw, sizeof saw));
    m = a_grid(true);
    m.rail.focused = true;
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_GRID, saw, sizeof saw));
    m = a_grid(true);
    m.overlay.active = true;
    m.overlay.kind = BS_SCREEN_menu;
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_GRID, saw, sizeof saw));
    CHECK_STR(saw, "saw movies_grid, menu over it, focus 0/0");
}

static void test_the_strip_checks_want_focus_on_it(void)
{
    bs_screen_model m = a_grid(true);
    m.focus = (bs_focus){2, 0};
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_STRIP_TOP, NULL, 0));
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_STRIP, NULL, 0));
    m.focus = (bs_focus){2, 5};
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_STRIP_TOP, NULL, 0));
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_STRIP, NULL, 0));
    m.focus = (bs_focus){1, 6};
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_STRIP, NULL, 0));
}

static void test_select_on_a_movie_page_only_on_play(void)
{
    char saw[160];
    bs_screen_model m = a_model(BS_SCREEN_movie_page);
    t_sections[0].kind = BS_SECTION_BUTTONS;
    t_sections[0].item_count = 3;
    t_items[0][0].lines[0] = (char *)"Play";
    t_items[0][0].primary = true;
    t_items[0][1].lines[0] = (char *)"Play from start";
    t_items[0][2].lines[0] = (char *)"Mark watched";
    m.section_count = 1;
    m.focus = (bs_focus){0, 0};
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_PLAY, saw, sizeof saw));
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_MOVIE_PAGE, saw, sizeof saw));
    m.focus = (bs_focus){0, 2}; /* the open-loop script's second round landed here and marked the Movie */
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_PLAY, saw, sizeof saw));
    CHECK_STR(saw, "saw movie_page, focus 0/2 \"Mark watched\"");
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_GRID, saw, sizeof saw));
}

static void test_overlays_playback_home_and_the_rail(void)
{
    char saw[160];
    bs_screen_model m = a_model(BS_SCREEN_playback);
    m.playback.phase = BS_PLAYBACK_PLAYING;
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_PLAYING, saw, sizeof saw));
    m.playback.phase = BS_PLAYBACK_MESSAGE;
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_PLAYING, saw, sizeof saw));

    m.playback.phase = BS_PLAYBACK_PAUSED;
    t_over[0] = (bs_model_section){.kind = BS_SECTION_BUTTONS, .items = t_over_items, .item_count = 2};
    t_over_items[0] = (bs_model_item){.lines = {(char *)"Keep watching"}};
    t_over_items[1] = (bs_model_item){.lines = {(char *)"Stop"}};
    m.overlay = (bs_model_overlay){.active = true, .kind = BS_SCREEN_exit_confirm, .sections = t_over,
                                   .section_count = 1, .focus = {0, 0}};
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_STOP_ASKED, saw, sizeof saw)); /* Right not taken yet */
    CHECK_STR(saw, "saw playback, exit_confirm over it, focus 0/0 \"Keep watching\"");
    m.overlay.focus.item = 1;
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_STOP_ASKED, saw, sizeof saw));
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_MENU, saw, sizeof saw));
    m.overlay.kind = BS_SCREEN_menu;
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_MENU, saw, sizeof saw));
    m.help.active = true; /* the keys overlay over it */
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_MENU, saw, sizeof saw));

    m = a_model(BS_SCREEN_home);
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_HOME, saw, sizeof saw));
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_RAIL_MOVIES, saw, sizeof saw));
    m.rail.focused = true;
    m.rail.focus_entry = BS_RAIL_HOME;
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_HOME, saw, sizeof saw));
    CHECK(!bs_bench_expect_check(&m, BS_BENCH_EXPECT_RAIL_MOVIES, saw, sizeof saw));
    m.rail.focus_entry = BS_RAIL_MOVIES;
    CHECK(bs_bench_expect_check(&m, BS_BENCH_EXPECT_RAIL_MOVIES, saw, sizeof saw));
    CHECK_STR(bs_bench_expect_name(BS_BENCH_EXPECT_RAIL_MOVIES), "the rail with focus on Movies");
}

static void test_the_bench_refuses_a_grid_not_sorted_a_to_z_or_filtered(void)
{
    char out[320];
    CHECK(!bs_bench_grid_refuses("Movies", true, "A–Z", false, out, sizeof out));
    CHECK(bs_bench_grid_refuses("Movies", false, "Recently Added", false, out, sizeof out));
    CHECK_CONTAINS(out, "the Movies grid is sorted Recently Added; the bench's script needs both grids sorted A-Z");
    CHECK(bs_bench_grid_refuses("Series", true, "A–Z", true, out, sizeof out));
    CHECK_CONTAINS(out, "the Series grid is filtered to Unwatched only;");
    CHECK(bs_bench_grid_refuses("Series", false, "Year", true, out, sizeof out));
    CHECK_CONTAINS(out, "the Series grid is sorted Year and filtered to Unwatched only;");
}

static void test_state_writes_fail_and_a_return_that_never_played_is_skipped(void)
{
    CHECK(bs_bench_state_untouched(7, 7));
    CHECK(!bs_bench_state_untouched(7, 8));
    CHECK(bs_bench_return_skipped(0, false));
    CHECK(!bs_bench_return_skipped(3, false));
    CHECK(bs_bench_return_skipped(3, true)); /* Codex R2L-2: the script skipped it */
}

static double core_only(double from, double to, double at, double done)
{
    const bs_bench_join j[] = {{at, done}};
    return bs_bench_cold_hidden_ms(from, to, j, 1);
}

/* Ticket 86 (US-5): the cold start counts the core's opening the baseline
 * sample hid. The sample runs 1000-4500 on the loop clock (3.5 s); the
 * window path reaches the core's join at 4700, so without the sample it
 * would have been there at 1200. */
static void test_a_core_faster_than_the_window_path_adds_nothing(void)
{
    CHECK(core_only(1000, 4500, 4700, 800) == 0);  /* done before the sample */
    CHECK(core_only(1000, 4500, 4700, 1150) == 0); /* done before the plain join */
}

static void test_a_core_finishing_inside_the_pause_adds_what_the_window_would_have_waited(void)
{
    CHECK(core_only(1000, 4500, 4700, 3000) == 1800); /* plain: join 1200, waits to 3000 */
    CHECK(core_only(1000, 4500, 4700, 4500) == 3300);
}

static void test_a_core_slower_than_the_window_path_adds_the_whole_pause(void)
{
    /* The loop waited 500 ms at the join (measured); a plain launch would
     * have waited 4000. */
    CHECK(core_only(1000, 4500, 4700, 5200) == 3500);
    CHECK(core_only(1000, 4500, 4700, 4600) == 3400);
}

static void test_no_pause_or_unknown_times_add_nothing(void)
{
    CHECK(core_only(0, 0, 4700, 5200) == 0); /* BIGSCREEN_BENCH_DRIVER_BASELINE: no sample */
    CHECK(core_only(1000, 4500, -1, 3000) == 0);
    CHECK(core_only(1000, 4500, 4700, -1) == 0);
}

/* Ticket 79b (US-20): kscreen-doctor is looked for on PATH first. */
static bool fake_exec(const char *path, void *ctx)
{
    return strcmp(path, (const char *)ctx) == 0;
}

static void test_a_command_is_found_on_path_or_not(void)
{
    CHECK(bs_bench_path_has("/usr/local/bin:/usr/bin", "kscreen-doctor", fake_exec, (void *)"/usr/bin/kscreen-doctor"));
    CHECK(!bs_bench_path_has("/app/bin:/usr/bin", "kscreen-doctor", fake_exec, (void *)"/usr/local/bin/kscreen-doctor"));
    CHECK(bs_bench_path_has("/a::/b", "x", fake_exec, (void *)"x")); /* an empty entry: the current folder */
    CHECK(!bs_bench_path_has(NULL, "x", fake_exec, (void *)"x"));
    CHECK(!bs_bench_path_has("", "x", fake_exec, (void *)"/x"));
}

/* The Display adapter's opener, joined first (bs_workers_start, at 4600),
 * then the core (at the workers stage). */
static void test_an_adapter_slower_than_the_core_and_the_window_path_adds_the_whole_pause(void)
{
    /* The adapter is done at 5500, after the core (3000) and after the
     * window reached it (4600); the window then works 100 ms to the core's
     * join at 5600. Without the pause it would still have waited for the
     * adapter until 5500: all of the sample was hidden. */
    const bs_bench_join slow[] = {{4600, 5500}, {5600, 3000}};
    CHECK(bs_bench_cold_hidden_ms(1000, 4500, slow, 2) == 3500);
    /* The adapter inside the pause (3000), the core earlier: the plain
     * window reaches the adapter at 1100, waits to 3000. */
    const bs_bench_join inside[] = {{4600, 3000}, {4700, 800}};
    CHECK(bs_bench_cold_hidden_ms(1000, 4500, inside, 2) == 1900);
    /* Both inside, the core later: after the adapter (3000) and 100 ms of
     * work the plain window reaches the core at 3100, waits to 4000. */
    const bs_bench_join both[] = {{4600, 3000}, {4700, 4000}};
    CHECK(bs_bench_cold_hidden_ms(1000, 4500, both, 2) == 2800);
    /* Opened on the main thread (no wait), the core as before. */
    const bs_bench_join main_thread[] = {{4600, -1}, {4700, 3000}};
    CHECK(bs_bench_cold_hidden_ms(1000, 4500, main_thread, 2) == core_only(1000, 4500, 4700, 3000));
}

/* Ticket 93 (US-15): the frame accounting, from synthetic interval lists.
 * -1 marks a frame after a sleep (or the first): no interval, a new run. */
static const double P = 1000.0 / 60;

static void feed(bs_bench_frames *f, const double *frames, size_t n, bool frame_callback)
{
    long run = 0;
    for (size_t i = 0; i < n; i++) {
        bool back = frames[i] >= 0;
        run = bs_bench_run_place(run, back);
        if (back)
            bs_bench_frames_add(f, P, frames[i], run, frame_callback);
    }
}

static void test_frame_accounting_on_time_and_a_run_start(void)
{
    double on_time[11] = {-1};
    for (int i = 1; i < 11; i++)
        on_time[i] = P;
    bs_bench_frames f = {0};
    feed(&f, on_time, 11, true);
    CHECK_INT(f.intervals, 10);
    CHECK_INT(f.slots, 10);
    CHECK_INT(f.missed, 0);
    CHECK_INT(f.fps_intervals, 7); /* the run's frames 2-4 are its start: from the 5th on */
    CHECK(fabs(bs_bench_frames_fps(&f, true) - 60) < 1e-9);
    bs_bench_frames_free(&f);
    feed(&f, on_time, 11, false); /* swap interval 1: every interval counts */
    CHECK_INT(f.fps_intervals, 10);
    bs_bench_frames_free(&f);
}

static void test_frame_accounting_a_late_frame_and_a_stall(void)
{
    const double frames[] = {-1, P, P, 2.0 * P, P, 4.3 * P, P};
    bs_bench_frames f = {0};
    feed(&f, frames, sizeof frames / sizeof frames[0], false);
    CHECK_INT(f.intervals, 6);
    CHECK_INT(f.slots, 1 + 1 + 2 + 1 + 4 + 1);
    CHECK_INT(f.missed, 1 + 3); /* the late frame missed one, the stall three */
    CHECK(fabs(bs_bench_frames_missed_pct(&f) - 40) < 1e-9);
    CHECK(fabs(bs_bench_frames_fps(&f, false) - 1000.0 * 6 / (10.3 * P)) < 1e-9);
    bs_bench_frames_free(&f);
    CHECK_INT(bs_bench_interval_slots(0.4 * P, P), 1); /* faster than the display: still a slot */
    CHECK_INT(bs_bench_interval_missed(1.5 * P, P), 0);
}

static void test_frame_accounting_a_sleep_between_starts_a_new_run(void)
{
    const double frames[] = {-1, P, P, -1, P, P, P, P};
    bs_bench_frames f = {0};
    feed(&f, frames, sizeof frames / sizeof frames[0], true);
    CHECK_INT(f.intervals, 6); /* nothing across the sleep */
    CHECK_INT(f.fps_intervals, 1); /* runs of 3 and 5 frames: only the second's 5th counts */
    CHECK(fabs(bs_bench_pct(f.iv, f.iv_n, 99) - P) < 1e-9);
    bs_bench_frames_free(&f);
    CHECK_INT(bs_bench_run_place(7, true), 8);
    CHECK_INT(bs_bench_run_place(7, false), 1);
}

static void test_the_one_percentile_is_nearest_rank(void)
{
    double v[] = {5, 1, 4, 2, 3};
    CHECK(bs_bench_pct(v, 5, 50) == 3);
    CHECK(bs_bench_pct(v, 5, 99) == 5);
    CHECK(bs_bench_pct(v, 5, 0) == 1);
    CHECK(isnan(bs_bench_pct(v, 0, 50)));
    double w[] = {20, 10};
    CHECK(bs_bench_pct_with_zeros(w, 2, 3, 50) == 0); /* three ready cards count 0 ms */
    CHECK(bs_bench_pct_with_zeros(w, 2, 3, 99) == 20);
    CHECK(isnan(bs_bench_pct_with_zeros(w, 0, 0, 50)));
    /* The presentation summary's swap-to-present latency uses it too: 15
     * presented frames 1..15 ms late, p95 is the 15th (the rounded
     * p * (n - 1) it used before gave the 14th). */
    bs_bench_present r[15];
    for (int i = 0; i < 15; i++)
        r[i] = (bs_bench_present){.phase = 0, .run = 1, .swap_ms = 100.0 * i, .state = BS_BENCH_PRESENT_SHOWN,
                                  .time_ms = 100.0 * i + 1 + i, .refresh_ms = 16.7};
    bs_bench_present_sum s;
    bs_bench_present_summarize(r, 15, 0, &s);
    CHECK(s.latency_p95_ms == 15);
    CHECK(s.latency_p50_ms == 8);
}

/* Ticket 251: the clock is the drawing GPU's, never another card's. On a
 * PRIME laptop (card1 the Intel iGPU, card2 the NVIDIA dGPU that draws)
 * the bench read card1's gt_act_freq_mhz, the first clock file it found. */
static void test_the_clock_is_the_drawing_gpus(void)
{
    const unsigned prime[3] = {0, BS_BENCH_PCI_INTEL, BS_BENCH_PCI_NVIDIA}; /* card0 absent */
    unsigned nv = bs_bench_gl_pci_vendor("NVIDIA Corporation", "NVIDIA GeForce GTX 1650/PCIe/SSE2");
    CHECK(nv == BS_BENCH_PCI_NVIDIA);
    CHECK(bs_bench_gl_pci_vendor("Intel", "Mesa Intel(R) UHD Graphics 630 (CFL GT2)") == BS_BENCH_PCI_INTEL);
    CHECK(bs_bench_gl_pci_vendor("AMD", "AMD Radeon RX 6600 (radeonsi, navi23, LLVM 18)") == BS_BENCH_PCI_AMD);
    CHECK(bs_bench_gl_pci_vendor("X.Org", "AMD Radeon Graphics (radeonsi)") == BS_BENCH_PCI_AMD);
    CHECK(bs_bench_gl_pci_vendor("Mesa", "llvmpipe (LLVM 18.1.8, 256 bits)") == 0);
    CHECK(bs_bench_gl_pci_vendor(NULL, NULL) == 0);
    /* EGL's own DRM card wins; without it, the only card of GL's vendor. */
    CHECK_INT(bs_bench_gpu_card(2, nv, prime, 3), 2);
    CHECK_INT(bs_bench_gpu_card(-1, nv, prime, 3), 2);
    CHECK_INT(bs_bench_gpu_card(-1, BS_BENCH_PCI_INTEL, prime, 3), 1);
    /* Never the first card with a clock: unknown is -1 (n/a). */
    CHECK_INT(bs_bench_gpu_card(-1, 0, prime, 3), -1);                   /* llvmpipe */
    CHECK_INT(bs_bench_gpu_card(-1, BS_BENCH_PCI_AMD, prime, 3), -1);    /* no such card */
    const unsigned two_nv[2] = {BS_BENCH_PCI_NVIDIA, BS_BENCH_PCI_NVIDIA};
    CHECK_INT(bs_bench_gpu_card(-1, nv, two_nv, 2), -1);                 /* which of two? */
    CHECK_INT(bs_bench_gpu_card(1, nv, two_nv, 2), 1);                   /* EGL says */
    CHECK_INT(bs_bench_gpu_card(0, nv, prime, 3), 2);                    /* EGL named an absent card */
    /* How each driver's clock is read; any other is n/a. */
    CHECK(bs_bench_gpu_clock_kind("i915") == BS_BENCH_CLOCK_I915);
    CHECK(bs_bench_gpu_clock_kind("xe") == BS_BENCH_CLOCK_XE);
    CHECK(bs_bench_gpu_clock_kind("amdgpu") == BS_BENCH_CLOCK_AMDGPU);
    CHECK(bs_bench_gpu_clock_kind("nvidia") == BS_BENCH_CLOCK_NVML);
    CHECK(bs_bench_gpu_clock_kind("nouveau") == BS_BENCH_CLOCK_NONE);
    CHECK(bs_bench_gpu_clock_kind(NULL) == BS_BENCH_CLOCK_NONE);
}

/* Ticket 252: which NVML device is the drawing GPU. Linux knows the
 * drawing card's PCI address; Windows doesn't, so it is NVML's only device
 * with an NVIDIA GL, else n/a. */
static void test_the_nvml_device(void)
{
    CHECK(bs_bench_nvml_device(true, BS_BENCH_PCI_NVIDIA, 1) == BS_BENCH_NVML_BY_BUS);
    CHECK(bs_bench_nvml_device(true, BS_BENCH_PCI_NVIDIA, 2) == BS_BENCH_NVML_BY_BUS);
    CHECK(bs_bench_nvml_device(false, BS_BENCH_PCI_NVIDIA, 1) == BS_BENCH_NVML_ONLY_DEVICE); /* winbox */
    CHECK(bs_bench_nvml_device(false, BS_BENCH_PCI_NVIDIA, 2) == BS_BENCH_NVML_NONE);        /* which one? */
    CHECK(bs_bench_nvml_device(false, BS_BENCH_PCI_NVIDIA, 0) == BS_BENCH_NVML_NONE);
    CHECK(bs_bench_nvml_device(false, BS_BENCH_PCI_INTEL, 1) == BS_BENCH_NVML_NONE);        /* the GL isn't NVIDIA's */
    CHECK(bs_bench_nvml_device(false, 0, 1) == BS_BENCH_NVML_NONE);
}

/* amdgpu's pp_dpm_sclk: the level marked '*' is the clock now. */
static void test_amdgpus_current_level(void)
{
    double cur, top;
    CHECK(bs_bench_parse_dpm_sclk("0: 500Mhz\n1: 1200Mhz *\n2: 2575Mhz\n", &cur, &top));
    CHECK(cur == 1200 && top == 2575);
    CHECK(bs_bench_parse_dpm_sclk("0: 700Mhz\n1: 1800Mhz\n2: 2400Mhz *\n", &cur, &top));
    CHECK(cur == 2400 && top == 2400);
    CHECK(!bs_bench_parse_dpm_sclk("0: 500Mhz\n1: 2575Mhz\n", &cur, &top)); /* none marked: n/a */
    CHECK(cur < 0);
    CHECK(!bs_bench_parse_dpm_sclk("", &cur, &top));
}

int main(void)
{
    RUN(test_frame_accounting_on_time_and_a_run_start);
    RUN(test_frame_accounting_a_late_frame_and_a_stall);
    RUN(test_frame_accounting_a_sleep_between_starts_a_new_run);
    RUN(test_the_one_percentile_is_nearest_rank);
    RUN(test_an_adapter_slower_than_the_core_and_the_window_path_adds_the_whole_pause);
    RUN(test_a_command_is_found_on_path_or_not);
    RUN(test_a_core_faster_than_the_window_path_adds_nothing);
    RUN(test_a_core_finishing_inside_the_pause_adds_what_the_window_would_have_waited);
    RUN(test_a_core_slower_than_the_window_path_adds_the_whole_pause);
    RUN(test_no_pause_or_unknown_times_add_nothing);
    RUN(test_the_grid_check_wants_a_movie_focused_with_the_strip_there);
    RUN(test_the_strip_checks_want_focus_on_it);
    RUN(test_select_on_a_movie_page_only_on_play);
    RUN(test_overlays_playback_home_and_the_rail);
    RUN(test_the_bench_refuses_a_grid_not_sorted_a_to_z_or_filtered);
    RUN(test_state_writes_fail_and_a_return_that_never_played_is_skipped);
    RUN(test_an_interval_misses_vsyncs_past_one_and_a_half_periods);
    RUN(test_one_late_frame_back_fails_however_many_frames_were_fine);
    RUN(test_a_runs_start_is_judged_as_one_span_with_the_frame_callback);
    RUN(test_idle_waits_for_artwork_up_to_the_cap);
    RUN(test_threads_that_start_or_end_count_as_wakeups);
    RUN(test_idle_process_cpu_is_judged_under_one_percent);
    RUN(test_json_strings_are_escaped);
    RUN(test_a_json_not_written_fails_the_run);
    RUN(test_a_run_that_stops_early_says_where);
    RUN(test_a_run_passes_only_when_complete);
    RUN(test_our_windows_modules_are_ours_in_any_case_or_path);
    RUN(test_unknown_modules_count_as_ours);
    RUN(test_driver_and_os_modules_are_not_ours);
    RUN(test_mesa_queue_threads_are_drivers);
    RUN(test_our_linux_threads_are_ours);
    RUN(test_only_sdls_wayland_cursor_thread_is_exempt);
    RUN(test_cursor_thread_is_in_neither_the_bar_nor_the_guard);
    RUN(test_split_counts_ours_and_driver_threads_by_module);
    RUN(test_split_keeps_modules_most_first_and_folds_the_rest);
    RUN(test_a_thread_counts_as_active_at_one_per_second);
    RUN(test_stored_baseline_parses);
    RUN(test_bad_stored_baselines_are_refused);
    RUN(test_rate_limit_is_a_quarter_over_plus_one);
    RUN(test_guard);
    RUN(test_presentation_summary);
    RUN(test_run_start_misses_are_counted_apart);
    RUN(test_frame_rate_skips_a_runs_start_only_with_the_frame_callback);
    RUN(test_a_phase_is_fullscreen_only_when_every_frame_was);
    RUN(test_windowed_keeps_the_cost_bar);
    RUN(test_fullscreen_judges_misses_and_the_interval_not_the_cost);
    RUN(test_the_clock_pin);
    RUN(test_home_scroll_takes_the_first_row_long_enough);
    RUN(test_the_grid_steps_hold_on_a_small_catalog);
    RUN(test_pin_commands_pin_max_first_and_undo_min_first);
    RUN(test_the_clock_is_the_drawing_gpus);
    RUN(test_amdgpus_current_level);
    RUN(test_the_nvml_device);
    return test_report();
}
