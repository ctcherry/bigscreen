/*
 * Real adapters for the core's ports, and the platform-side services the
 * binary needs. Adapters that pull in heavy libraries (libcurl, libmpv,
 * Wayland, SDL) get their own static library so the core tests never link
 * them.
 */
#ifndef BS_PLATFORM_H
#define BS_PLATFORM_H

#include <stdio.h>

#include "core/log.h"
#include "core/paths.h"
#include "core/ports.h"

/* This host's folders (core/paths.h): its flavour, its environment lookup
 * and fallback, and the account name. False when they can't be found. */
bool bs_host_paths(bs_paths *out);

/* The fs and clock ports, per OS (fs_posix.c / fs_win32.c, clock_posix.c /
 * clock_win32.c); each build has one pair. */
const bs_fs_port *bs_posix_fs(void);
const bs_clock_port *bs_posix_clock(void);
const bs_fs_port *bs_win32_fs(void);
const bs_clock_port *bs_win32_clock(void);
/* This build's pair, for shared code: the posix ports on Linux, the win32
 * ones on Windows. */
const bs_fs_port *bs_host_fs(void);
const bs_clock_port *bs_host_clock(void);

/* Where shipped data (fonts/) sits next to the binary, per OS: the exe's
 * folder on Windows (GetModuleFileNameW), <exe>/../share/bigscreen on Linux
 * (/proc/self/exe). In the core's '/' form; NULL if the binary can't be
 * found. Free it. */
char *bs_data_root_next_to_binary(void);
/* The data folder compiled in at install time (Linux: <datadir>/bigscreen),
 * or NULL where there is none (Windows: only the one next to the exe). */
const char *bs_data_root_installed(void);
/* The fs port's asynchronous probe_start (ports.h) answers on a worker
 * thread (fs_probe.c): the wake function is called (from that thread) when
 * an answer is queued, and the loop calls bs_fs_probe_drain on the core's
 * thread to deliver each one (bs_core_on_fs_result). Returns how many. */
void bs_fs_probe_set_wake(void (*wake)(void));
size_t bs_fs_probe_drain(void (*deliver)(void *ctx, uint64_t id, int err), void *ctx);

/* Log sink writing every message to stderr and, once opened, to a file. */
typedef struct bs_log_file_sink {
    FILE *file;
} bs_log_file_sink;

/* Installs the sink (stderr only until bs_log_file_sink_open). */
void bs_log_file_sink_install(bs_log_file_sink *sink);
/* A log over this size at open is renamed to <log>.1 (one generation). */
#define BS_LOG_ROTATE_BYTES (4LL * 1024 * 1024)
/* Opens the log file for appending, created 0600 (a private DACL on
 * Windows), after moving a log over BS_LOG_ROTATE_BYTES aside. 0 or
 * errno. */
int bs_log_file_sink_open(bs_log_file_sink *sink, const char *path);
void bs_log_file_sink_close(bs_log_file_sink *sink);

#endif
