/* The real clock port. */
#include "platform/platform.h"

#include <time.h>

#include "osfile/mono.h"

static int64_t to_ms(clockid_t id)
{
    struct timespec ts;
    clock_gettime(id, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The one monotonic clock (osfile/mono.h), which the loop reads too. */
static int64_t monotonic_ms(void *self) { return bs_mono_ns() / 1000000; }
static int64_t wall_ms(void *self) { return to_ms(CLOCK_REALTIME); }

static const bs_clock_port posix_clock = {
    .self = NULL,
    .monotonic_ms = monotonic_ms,
    .wall_ms = wall_ms,
};

const bs_clock_port *bs_host_clock(void) { return &posix_clock; }
