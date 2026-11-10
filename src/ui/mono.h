/* The loop's clock: CLOCK_MONOTONIC in fractional ms, the same clock (and
 * origin) as the host's Clock port, so core deadlines and tween times
 * compare directly. On Windows, winpthreads' CLOCK_MONOTONIC is
 * QueryPerformanceCounter from its origin, as clock_win32.c. */
#ifndef BS_UI_MONO_H
#define BS_UI_MONO_H

#include <time.h>

static inline double bs_mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
}

#endif
