/* The monotonic clock on POSIX; see mono.h. */
#include "osfile/mono.h"

#include <time.h>

int64_t bs_mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}
