/* The real clock port on Windows. */
#include "platform/platform.h"

#include <windows.h>

#include "osfile/mono.h"

/* The one monotonic clock (osfile/mono.h), which the loop reads too. */
static int64_t monotonic_ms(void *self) { return bs_mono_ns() / 1000000; }

/* FILETIME counts 100 ns ticks since 1601-01-01; the port wants ms since 1970. */
#define FILETIME_UNIX_EPOCH_MS INT64_C(11644473600000)

static int64_t wall_ms(void *self)
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (int64_t)(ticks / 10000) - FILETIME_UNIX_EPOCH_MS;
}

static const bs_clock_port win32_clock = {
    .self = NULL,
    .monotonic_ms = monotonic_ms,
    .wall_ms = wall_ms,
};

const bs_clock_port *bs_win32_clock(void) { return &win32_clock; }
const bs_clock_port *bs_host_clock(void) { return &win32_clock; }
