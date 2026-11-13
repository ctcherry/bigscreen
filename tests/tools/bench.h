/*
 * Design D-stalls' benchmarks: one program (bench_stalls.c) that runs each
 * bench_*.c over a catalog from gen.h in a temp folder. Registered with
 * meson's benchmark(); run it from a release build dir
 * (`meson test --benchmark -C <release dir>`) on the parent commit and on
 * the step's commit, and compare the two. The machine may be busy, so the
 * ratio is the number to read, not the times.
 */
#ifndef BS_TEST_BENCH_H
#define BS_TEST_BENCH_H

#include <time.h>

/* CPU time used so far, in ms (clock()). */
static inline double bench_cpu_ms(void) { return (double)clock() * 1000.0 / CLOCKS_PER_SEC; }

/* Each bench gets a fresh folder of its own for its stores. */
void bench_home(const char *dir);

#endif
