/*
 * The fs port's asynchronous probe_start (ports.h), shared by fs_posix.c and
 * fs_win32.c: one short-lived thread per probe. Answers are delivered by
 * bs_fs_probe_drain (platform.h).
 */
#ifndef BS_PLATFORM_FS_PROBE_H
#define BS_PLATFORM_FS_PROBE_H

#include <stdint.h>

#include <stddef.h>

/* Runs probe(NULL, path) on its own detached thread and queues its answer
 * under `id`. If no thread can be started (the process is out of threads),
 * the probe runs on the caller's thread instead: its answer is the file's,
 * never the thread's failure code (PL-23). */
void bs_fs_probe_start(int (*probe)(void *self, const char *path), const char *path, uint64_t id);

/* Frees a list_subdirs result and empties it (both fs ports, on error). */
void bs_fs_names_free(char ***names, size_t *count);

#endif
