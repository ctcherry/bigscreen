/*
 * `--bench`'s report (ticket 93, US-15): what a run measured, filled in by
 * bench.c as one results struct, judged into bars, then written as the
 * text report and the JSON. bench.c keeps the script and the hooks; this
 * file only reads the struct, so a test can render a fixed one
 * (tests/ui/test_bench_report.c). No OS call and no GL here.
 */
#ifndef BS_UI_BENCH_REPORT_H
#define BS_UI_BENCH_REPORT_H

#include <stdbool.h>
#include <stdio.h>

#include "platform/art_io.h"
#include "platform/art_store.h"
#include "ui/bench_rules.h"
#include "ui/cold_start.h"
#include "ui/gfx.h"

#define BS_BENCH_REPORT_PHASES 10 /* bench.c's phases, in its order */
#define BS_BENCH_REPORT_BARS 96
#define BS_BENCH_REPORT_THREADS 12

typedef enum bs_bench_bar_verdict {
    BS_BENCH_BAR_PASS,
    BS_BENCH_BAR_FAIL,
    BS_BENCH_BAR_SKIP,
    BS_BENCH_BAR_INFO, /* reported, not judged */
} bs_bench_bar_verdict;

typedef struct bs_bench_bar {
    const char *phase;
    const char *what;
    double value, limit; /* NAN: none */
    const char *unit;
    bs_bench_bar_verdict v;
    const char *note; /* NULL none */
} bs_bench_bar;

/* An idle phase's busiest threads (named while they still ran). */
typedef struct bs_bench_thread_row {
    unsigned long tid;
    long n;
    char name[96];
    char origin[64];
    bool ours, compositor;
} bs_bench_thread_row;

/* One phase's numbers, as the report prints them. */
typedef struct bs_bench_phase_result {
    /* What the phase is (bench.c's phase table). */
    const char *name, *what;
    bool animating, silent, idle, is_return;
    bool ran;
    /* Never entered on purpose, why (ticket 161: home-scroll with no Home
     * row long enough to scroll): a skip bar, not a failure. NULL none. */
    const char *skipped;
    double secs;
    long frames, late_frames, fs_frames;
    /* Frames: swap to swap of back-to-back frames (bs_bench_frames). */
    long swap_intervals, slots, missed, fps_intervals;
    /* Of them, at runs' starts (ticket 257, bs_bench_frames): the runs,
     * those with a miss there, and the misses and slots there. */
    long runs, runs_start_missed, start_missed, start_slots;
    double i50, i99, missed_pct, fps, fps_all;
    long cb_intervals;
    double cb50, cb99;
    /* Frame cost and input latency, ms; NAN when none. */
    double c50, c95, g95, t95, l50, l99;
    long tot_n; /* CPU+GPU samples */
    double cpu_pct, sw_s;
    long sw_all, sw_main;
    long wakes, sleeps;
    double wake_max_ms;
    /* Card art. */
    size_t cards_shown, cards_bare, card_frames_bare, art_ready_n;
    double rdy50, rdy95, rdymax, wait95, wait99;
    double upload_max_ms, upload_max_any_ms;
    /* The way back from playback (tickets 41, 84). */
    size_t returns, return_frames, return_makes;
    double return_make_max_ms, return_frame_max_ms, return_storage_ms;
    long back_frames, back_intervals, back_missed;
    double back_longest_ms;
    /* Art I/O of the loads finished in the phase. */
    bool io_any;
    bs_art_io_summary io;
    /* Idle phases: the threads that woke. */
    bool switches_known;
    bs_bench_split split;
    bs_bench_thread_row top[BS_BENCH_REPORT_THREADS];
    int top_n;
    /* Presentation feedback (with pres_on). */
    bs_bench_present_sum ps;
    /* The GPU: busy per frame (NAN unknown), the timer's mean, its clock. */
    double gpu_busy_per_frame, gpu_mean;
    long mhz_n;
    double mhz_mean, mhz_p50;
    /* Per layer (with layers): mean and p95, and whether any were timed. */
    bool layer_any;
    double layer_mean[BS_GFX_LAYER_COUNT], layer_p95[BS_GFX_LAYER_COUNT];
    /* The bars' notes for this phase (filled when judged). */
    char cost_note[160], fps_note[96], cap_note[160], back_note[96];
    /* The Artwork Pipeline's images made during the phase (ticket 256),
     * and the idle bars' note when that skipped them. */
    size_t art_made;
    char art_note[64];
    char run_start_note[160];
    char guard_what[160], guard_note[96], modules_note[512], cursor_note[48];
} bs_bench_phase_result;

typedef struct bs_bench_results {
    const char *backend, *gl_renderer;
    int fb_w, fb_h;
    double hz, budget_ms;
    const char *pacing, *pacing_json;
    bool timer_queries, owns, pres_on;
    bool layers;
    int ncols; /* layers reported */
    unsigned long main_tid;
    /* The cold start. */
    double cold_ms, cold_hidden_ms, base_pause_ms; /* cold_ms < 0: never reached */
    int stage_n;
    const char *stage_name[BS_COLD_COUNT];
    double stage_ms[BS_COLD_COUNT];
    /* The art store (none: store_known false). */
    bool store_known;
    bs_art_store_stats store;
    /* The driver baseline (base_from NULL: unknown). */
    const char *base_from;
    bs_bench_driver drv_base;
    bs_bench_split base_split;
    bs_bench_phase_result ph[BS_BENCH_REPORT_PHASES];
    bs_art_io_summary io_all;
    bool return_skipped;
    /* The wait for the Artwork Pipeline before idle (ticket 256); none
     * when art_known is false (no pipeline to ask). */
    bool art_known, art_capped;
    double art_waited_ms;
    size_t art_wait_made;
    unsigned player_loads;
    double gpu_max_mhz;
    bool capacity;
    bs_bench_gpu_clocks clocks;
    int standby_s;
    bool writes_known;
    unsigned long long writes0, writes1;
    bool complete, gave_up;
    const char *stop_note;
    /* The OS's wording (bench_os.h). */
    const char *switches_label, *wakeup_bar, *gpu_clock_hint;
    const char *gpu_clock_source; /* where the clock was read: "sysfs", "NVML" or "n/a"; NULL = "sysfs" (tickets 251, 252) */
    /* Judged. */
    bs_bench_bar bars[BS_BENCH_REPORT_BARS];
    int nb;
    char capacity_what[96];
} bs_bench_results;

/* The cold start's bar, as bench.c's COLD_START_BAR_MS. */
#define BS_BENCH_COLD_START_BAR_MS 1000.0

/* Judges `r` into its bars (r->bars, in the report's order). */
void bs_bench_report_judge(bs_bench_results *r);
/* True when no bar failed. */
bool bs_bench_report_held(const bs_bench_results *r);
/* The text report up to and including the verdict line, to `out`. */
void bs_bench_report_text(const bs_bench_results *r, FILE *out);
/* The JSON; its "pass" is bs_bench_run_passes with the JSON written (what
 * the file can say of itself). */
void bs_bench_report_json(const bs_bench_results *r, FILE *jf);

#endif
