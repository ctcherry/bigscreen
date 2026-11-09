/*
 * Real adapters for the core's ports, and the platform-side services the
 * binary needs. Adapters that pull in heavy libraries (libcurl, libmpv,
 * Wayland, SDL) get their own static library so the core tests never link
 * them; this one stays POSIX-only.
 */
#ifndef BS_PLATFORM_H
#define BS_PLATFORM_H

#include <stdio.h>

#include "core/log.h"
#include "core/ports.h"

const bs_fs_port *bs_posix_fs(void);
const bs_clock_port *bs_posix_clock(void);

/* Log sink writing every message to stderr and, once opened, to a file. */
typedef struct bs_log_file_sink {
    FILE *file;
} bs_log_file_sink;

/* Installs the sink (stderr only until bs_log_file_sink_open). */
void bs_log_file_sink_install(bs_log_file_sink *sink);
/* Opens the log file for appending. 0 or errno. */
int bs_log_file_sink_open(bs_log_file_sink *sink, const char *path);
void bs_log_file_sink_close(bs_log_file_sink *sink);

#endif
