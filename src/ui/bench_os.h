/*
 * The OS half of `--bench` (bench.h; ADR 0012). bench.c keeps the policy:
 * the script, the phases, the bars and the report. These read the process
 * and turn the display off and on:
 *
 *   bench_os_linux.c  /proc/self (stat, task/<tid>/status and comm),
 *                     CLOCK_BOOTTIME, kscreen-doctor
 *   bench_os_win32.c  GetProcessTimes, NtQuerySystemInformation's per-thread
 *                     ContextSwitches, GetThreadDescription and each
 *                     thread's start module, SC_MONITORPOWER and SendInput
 *
 * Each sorts its threads into bigscreen's own and a driver's or the OS's
 * with bench_rules.h: Windows by start module, Linux by comm.
 */
#ifndef BS_UI_BENCH_OS_H
#define BS_UI_BENCH_OS_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>

#include "ui/bench_rules.h"

/* One thread's context switch count so far. */
typedef bs_bench_switches bs_bench_os_switches; /* bench_rules.h */

/* What bs_bench_os_thread_switches counts, for the report: "voluntary
 * context switches" on Linux, "context switches (all)" on Windows. */
extern const char bs_bench_os_switches_label[];
/* The idle wakeup bar's wording, naming what is counted: bigscreen's own
 * threads (bench_rules.h). */
extern const char bs_bench_os_wakeup_bar[];
/* How the display is turned off with BIGSCREEN_BENCH_DPMS=1, for the
 * standby prompt ("kscreen-doctor"). */
extern const char bs_bench_os_display_off_how[];
/* The manual route's hint for turning the display off by hand, in
 * parentheses with a leading space, or "" when there is none. */
extern const char bs_bench_os_manual_hint[];

/* Process CPU time so far (user + system, every thread), ms. */
double bs_bench_os_cpu_ms(void);
/* This process's GPU time so far on the render engine, ms, as the kernel
 * counts it per client (Linux: /proc/self/fdinfo's drm-engine-render, i915,
 * or drm-engine-gfx, amdgpu): its own work only, the upload thread's
 * included, without other processes' (the compositor's) that a GL timer
 * query spanning a preemption counts. -1 when the OS or driver won't say
 * (Windows; Linux's xe, which counts cycles). Ticket 42. */
double bs_bench_os_gpu_busy_ms(void);
/* Chooses the GPU whose clock the bench reads: the one that draws (ticket
 * 251), from the current GL context (call it at create, context current;
 * gl_vendor/gl_renderer are GL_VENDOR and GL_RENDERER). Linux: EGL's DRM
 * card, else the only card of GL_VENDOR's PCI vendor (bench_rules.h),
 * never another card's clock; logs which and how. Windows: nothing (no
 * clock is read there). */
void bs_bench_os_gpu_select(const char *gl_vendor, const char *gl_renderer);
/* The drawing GPU's clock now, MHz, and its top clock in *max_mhz (Linux:
 * i915, xe or amdgpu sysfs, or NVML for NVIDIA's driver, read on a thread
 * of its own when a swap asks, the latest reading returned); -1 when
 * unknown (Windows, other drivers, no card chosen): the report says n/a.
 * A frame's GPU ms grow when the governor clocks down without the work
 * growing, which a light load (no composite: direct scanout) invites.
 * Tickets 42, 251. */
double bs_bench_os_gpu_mhz(double *max_mhz);
/* Where bs_bench_os_gpu_mhz read, for the report, asked when the results
 * are filled: "sysfs", "NVML" only once NVML loaded and answered, else
 * "n/a". */
const char *bs_bench_os_gpu_clock_source(void);
/* The GPU clock's limits, from the card bs_bench_os_gpu_mhz reads (Linux:
 * i915 or xe sysfs); `known` false elsewhere (Windows, other drivers).
 * Ticket 60's capacity diagnostic. */
void bs_bench_os_gpu_clocks(bs_bench_gpu_clocks *out);
/* Where the bench can't read the clock: how to watch and pin it by hand,
 * one or more lines; "" where bs_bench_os_gpu_clocks does (Linux). */
extern const char bs_bench_os_gpu_clock_hint[];
/* How long ago the process started, ms (on Linux, a plain launch counts
 * from its watcher parent's start: the same exe, forked after loading). */
double bs_bench_os_since_start_ms(void);
/* Fills `out` with up to `max` (thread id, count) pairs, one per thread of
 * this process. Returns how many; 0 when the OS wouldn't say. */
int bs_bench_os_thread_switches(bs_bench_os_switches *out, int max);
/* The calling thread's id, as bs_bench_os_thread_switches names it. Call it
 * on the loop thread (bench.c does, at create). */
unsigned long bs_bench_os_main_thread_id(void);
/* A thread of this process, named for the report and sorted into ours or
 * a driver's/the OS's (bench_rules.h). */
typedef struct bs_bench_os_thread {
    /* Its name ("art-0"; Linux: comm, Windows: GetThreadDescription) and,
     * on Windows, the module it started in: "art-0 (ucrtbase.dll)". "?"
     * when the OS won't say (it may have ended). */
    char name[96];
    /* What tells a driver's thread from ours, and groups the driver/OS
     * threads in the report: Windows the start module ("nvoglv64.dll"),
     * Linux the comm. "?" when unknown. */
    char origin[64];
    bool ours; /* unknown counts as ours */
    /* SDL's Wayland cursor thread: driven by the compositor, in neither
     * count (ours is false then). */
    bool compositor;
} bs_bench_os_thread;
void bs_bench_os_thread_info(unsigned long tid, bs_bench_os_thread *out);
/* Turn the display off and back on (BIGSCREEN_BENCH_DPMS=1). They return
 * at once; failures are logged. */
void bs_bench_os_display_off(SDL_Window *window);
void bs_bench_os_display_on(SDL_Window *window);

#endif
