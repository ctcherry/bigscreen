/*
 * Platform file I/O (spec module 6, ADR 0012): every file bigscreen writes
 * outside the core (the display-mode marker, the log, artwork, screenshots,
 * --bench output) is opened here. Every handle is non-inheritable, so a
 * child process never holds one open. Paths are UTF-8 with '/' separators;
 * the win32 side converts them to UTF-16 at the edge.
 *
 * osfile_posix.c: open() with O_CLOEXEC, rename().
 * osfile_win32.c: CreateFileW, MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH).
 * osfile_temp.c, osfile_log.c: shared, over the calls above.
 *
 * Plain libc only, no core headers, so the display library and the
 * Supervisor (cli/watcher.h) can link it too. Functions that return a FILE * return NULL
 * with errno set on failure; the others return 0 or an errno value.
 */
#ifndef BS_OSFILE_H
#define BS_OSFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Opens an existing file for reading (binary). */
FILE *bs_osfile_open_read(const char *path);

/* Opens a file for appending, creating it if needed (`mode` as for
 * bs_osfile_create_new, for a new file only; on posix less the umask). */
FILE *bs_osfile_open_append(const char *path, unsigned mode);

/* Creates a new file for writing; fails with EEXIST if it is already
 * there. `mode` is the posix permission bits for it. On win32 a mode with
 * no group or other bits (0600) gives the file a private DACL (the current
 * user, SYSTEM and Administrators); any other mode inherits the folder's
 * ACL. */
FILE *bs_osfile_create_new(const char *path, unsigned mode);

/* Write a temp file beside `path` (`<path>.tmp-<pid>-<n>`), then put it in
 * place in one step: readers see the old file or the whole new one, never
 * a part.
 *
 *     bs_osfile_replace r;
 *     int err = bs_osfile_replace_begin(&r, path, 0644);
 *     if (!err) { fwrite(..., r.file); err = bs_osfile_replace_commit(&r, false); }
 *
 * After begin succeeds, call exactly one of commit or abort.
 *
 * On posix a reader that has the old file open keeps reading the old
 * contents. Windows may refuse to replace a file while anything has it
 * open (Wine does): the commit retries for about 100 ms, then fails with
 * EACCES and leaves the old file. */
typedef struct bs_osfile_replace {
    FILE *file; /* write to this */
    char *path;
    char *tmp;
} bs_osfile_replace;

/* Creates the temp file (`mode` as for bs_osfile_create_new). */
int bs_osfile_replace_begin(bs_osfile_replace *r, const char *path, unsigned mode);
/* Closes the temp file and moves it over `path`. `sync` makes it durable,
 * for files that must survive a power cut (the display-mode marker): the
 * data is flushed to the disk first (fsync / FlushFileBuffers) and the
 * move itself after (posix: fsync of the folder; win32: MoveFileExW's
 * WRITE_THROUGH). On failure the temp file is deleted and `path` is left
 * as it was; a failed folder sync after the move is reported with the new
 * file in place (DC-16). */
int bs_osfile_replace_commit(bs_osfile_replace *r, bool sync);
/* Closes and deletes the temp file; `path` is left as it was. */
void bs_osfile_replace_abort(bs_osfile_replace *r);

/* Deletes a file. ENOENT if it isn't there. */
int bs_osfile_remove(const char *path);

/* Moves a file to `to`, replacing any file there (rename(); on win32
 * MoveFileExW with REPLACE_EXISTING, retried for about 100 ms while
 * something has either open). ENOENT if `from` isn't there. */
int bs_osfile_rename(const char *from, const char *to);

/* The size of a regular file in bytes. ENOENT if it isn't there; EISDIR
 * for a folder. */
int bs_osfile_size(const char *path, long long *size);

/* How many regular files sit directly in `dir` (none of its subfolders,
 * no dot files, no replace's temp files), and their total size in bytes. */
int bs_osfile_dir_usage(const char *dir, size_t *files, long long *bytes);

/* ---- A replace's leftovers (osfile_temp.c, shared) ------------------------------ */

/* Whether `name` is a replace's temp file: `<anything>.tmp-<pid>-<n>`. A
 * write killed between begin and commit leaves one for good. */
bool bs_osfile_is_temp(const char *name);
/* How old a temp file must be before a sweep deletes it: far past any
 * write still in progress, a closing instance's included. */
#define BS_OSFILE_TEMP_STALE_S 3600
/* Deletes the temp files directly in `dir` last written more than
 * older_than_s ago; *removed says how many went. Each folder's owner runs
 * it at start (DC-16): the display-mode marker's folder (the Display
 * adapter), the art folder (the artwork workers) and the program cache. */
int bs_osfile_sweep_temps(const char *dir, int older_than_s, size_t *removed);

/* A file opened for positional reads and writes (the art store's pack):
 * no shared file position, so threads may read one handle at once.
 * Shared for reading, writing and deleting with every other handle, like
 * bs_osfile_open_read; not inheritable.
 *
 * osfile_posix.c: open(), pread(), pwrite(), ftruncate(), fsync().
 * osfile_win32.c: CreateFileW, ReadFile / WriteFile with the offset in an
 * OVERLAPPED (on a synchronous handle), SetFileInformationByHandle,
 * FlushFileBuffers. */
typedef struct bs_osfile_fd bs_osfile_fd;

/* Opens an existing file for reading, or with `write` for reading and
 * writing, creating it (`mode` as for bs_osfile_create_new) if missing. */
int bs_osfile_fd_open(const char *path, bool write, unsigned mode, bs_osfile_fd **out);
void bs_osfile_fd_close(bs_osfile_fd *f);
/* Reads up to `len` bytes at `offset`; *got is less only at the end of
 * the file. */
int bs_osfile_pread(bs_osfile_fd *f, void *buf, size_t len, long long offset, size_t *got);
/* Writes all `len` bytes at `offset`. */
int bs_osfile_pwrite(bs_osfile_fd *f, const void *buf, size_t len, long long offset);
int bs_osfile_fd_size(bs_osfile_fd *f, long long *size);
/* Cuts (or extends) the file to `size` bytes. */
int bs_osfile_fd_truncate(bs_osfile_fd *f, long long size);
/* Flushes the file's data to the disk (fsync / FlushFileBuffers). */
int bs_osfile_fd_sync(bs_osfile_fd *f);

/* The regular files directly in `dir` (no subfolders, no dot files), in no
 * particular order: each name (malloc'd) and its modification time, in
 * units that only compare with other times from this OS (ns since 1970 on
 * posix, FILETIME's 100 ns on win32). Free with bs_osfile_list_free. */
typedef struct bs_osfile_entry {
    char *name;
    int64_t mtime;
} bs_osfile_entry;

int bs_osfile_list_files(const char *dir, bs_osfile_entry **entries, size_t *count);
void bs_osfile_list_free(bs_osfile_entry *entries, size_t count);

/* ---- The log's line (osfile_log.c, shared) -------------------------------------- */

/* Every log line bigscreen writes, the app's sink (log_sink.c) and the
 * instance layer's lines before it (instance.c), is spelled here once:
 *
 *     2026-11-10T01:24:25.123 info  app: message
 *
 * local time to the millisecond, the level padded to five, the module. */
#define BS_OSFILE_LOG_STAMP_MAX 32
/* Now, as the line's stamp ("-" if the local time can't be had). */
void bs_osfile_log_stamp(char stamp[BS_OSFILE_LOG_STAMP_MAX]);
/* Writes one line and flushes it, so the file has each line as it is
 * logged however the stream is buffered. */
void bs_osfile_log_write(FILE *out, const char *stamp, const char *level, const char *module, const char *message);

#endif
