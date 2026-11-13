/*
 * The fs port's asynchronous probe_start (ports.h), shared by fs_posix.c and
 * fs_win32.c: one short-lived thread per probe. Answers are delivered by
 * bs_fs_probe_drain (platform.h).
 */
#ifndef BS_PLATFORM_FS_PROBE_H
#define BS_PLATFORM_FS_PROBE_H

#include <stdint.h>

#include "core/ports.h"

/* Runs bs_fs_probe_classify(fs, path, share_root) (core/fs_errors.h) on its
 * own detached thread and queues the result under `id`. Both strings are
 * copied (share_root may be NULL). If no thread can be started, queues
 * {.err = <pthread_create's code>, .share_up = false, .root_err = -1} at
 * once. */
void bs_fs_probe_start(const bs_fs_port *fs, const char *path, const char *share_root, uint64_t id);

#endif
