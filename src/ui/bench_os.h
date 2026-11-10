/*
 * The OS half of `--bench` (bench.h; ADR 0012). bench.c keeps the policy:
 * the script, the phases, the bars and the report. These read the process
 * and turn the display off and on:
 *
 *   bench_os_linux.c  /proc/self (stat, task/<tid>/status), CLOCK_BOOTTIME,
 *                     kscreen-doctor
 *   bench_os_win32.c  GetProcessTimes, NtQuerySystemInformation's per-thread
 *                     ContextSwitches, SC_MONITORPOWER and SendInput
 */
#ifndef BS_UI_BENCH_OS_H
#define BS_UI_BENCH_OS_H

#include <SDL3/SDL.h>
#include <stdbool.h>

/* One thread's context switch count so far. */
typedef struct bs_bench_os_switches {
    unsigned long tid;
    long long count;
} bs_bench_os_switches;

/* What bs_bench_os_thread_switches counts, for the report: "voluntary
 * context switches" on Linux, "context switches (all)" on Windows. */
extern const char bs_bench_os_switches_label[];
/* The idle wakeup bar's wording, naming what is counted. */
extern const char bs_bench_os_wakeup_bar[];
/* How the display is turned off with BIGSCREEN_BENCH_DPMS=1, for the
 * standby prompt ("kscreen-doctor"). */
extern const char bs_bench_os_display_off_how[];
/* The manual route's hint for turning the display off by hand, in
 * parentheses with a leading space, or "" when there is none. */
extern const char bs_bench_os_manual_hint[];

/* Process CPU time so far (user + system, every thread), ms. */
double bs_bench_os_cpu_ms(void);
/* How long ago the process started, ms. */
double bs_bench_os_since_start_ms(void);
/* Fills `out` with up to `max` (thread id, count) pairs, one per thread of
 * this process. Returns how many; 0 when the OS wouldn't say. */
int bs_bench_os_thread_switches(bs_bench_os_switches *out, int max);
/* The calling thread's id, as bs_bench_os_thread_switches names it. Call it
 * on the loop thread (bench.c does, at create). */
unsigned long bs_bench_os_main_thread_id(void);
/* Turn the display off and back on (BIGSCREEN_BENCH_DPMS=1). They return
 * at once; failures are logged. */
void bs_bench_os_display_off(SDL_Window *window);
void bs_bench_os_display_on(SDL_Window *window);

#endif
