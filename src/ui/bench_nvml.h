/*
 * The bench's NVIDIA clock reader (tickets 251, 252): NVML, opened at run
 * time by the OS's file (bench_os_linux.c: libnvidia-ml.so.1; bench_os_win32.c:
 * System32's nvml.dll), on a thread of its own. A swap only asks; the thread
 * reads the clock once per ask and sleeps otherwise (idle draws no
 * wakeups), and the swap takes its latest reading, a frame old at most.
 * Opening and NVML's init run on that thread, off the frame path and the
 * cold start. Any failure leaves the clock unknown (-1: the report's n/a).
 */
#ifndef BS_UI_BENCH_NVML_H
#define BS_UI_BENCH_NVML_H

#include <stdbool.h>
#include <stddef.h>

/* Opens NVML's library: the handle, or NULL with a reason in `why`. */
typedef void *(*bs_bench_nvml_opener)(char *why, size_t why_size);

/* Starts the reader for the device at PCI address `bus` ("0000:01:00.0"),
 * or with `bus` NULL for NVML's only device (bs_bench_nvml_device: more
 * than one, or a GL that isn't NVIDIA's, is n/a). False if the thread
 * couldn't start. */
bool bs_bench_nvml_start(bs_bench_nvml_opener open, const char *bus, unsigned gl_vendor);
/* Whether NVML loaded and answered for the device (a reading came). */
bool bs_bench_nvml_reading(void);
/* The latest reading in MHz (-1 none yet, or NVML failed) and the top clock
 * in *max_mhz; asks the thread for the next. */
double bs_bench_nvml_mhz(double *max_mhz);

#endif
