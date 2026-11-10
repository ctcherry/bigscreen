/*
 * The fs port's asynchronous probe_start (ports.h), shared by fs_posix.c and
 * fs_win32.c: one short-lived thread per probe. Answers are delivered by
 * bs_fs_probe_drain (platform.h).
 */
#ifndef BS_PLATFORM_FS_PROBE_H
#define BS_PLATFORM_FS_PROBE_H

#include <stdint.h>

/* Runs probe(NULL, path) on its own detached thread and queues its answer
 * under `id`. If no thread can be started, the failure is queued at once. */
void bs_fs_probe_start(int (*probe)(void *self, const char *path), const char *path, uint64_t id);

#endif
