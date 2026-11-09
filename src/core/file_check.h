/*
 * `bigscreen --check --files` (ticket 21, spec module 18): every file the
 * Catalog Sources list (Radarr's Movie files, Sonarr's Episode files) is
 * rewritten through Path Mapping and opened (open() and a first read,
 * the fs port's probe_readable), and the failures are grouped by reason:
 * not found, permission denied, read error, plus files no [[path_map]]
 * rule covers. It never writes Unplayable marks or anything else.
 *
 * Synchronous: CLI only (it would stall the window).
 */
#ifndef BS_FILE_CHECK_H
#define BS_FILE_CHECK_H

#include <stddef.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/util.h"

typedef struct bs_file_check {
    size_t movie_files;   /* listed by Radarr */
    size_t episode_files; /* listed by Sonarr, each multi-episode file once */
    /* char *, sorted: Media Share paths, except `unmapped` (as the source
     * reports them). */
    bs_ptr_list not_found;
    bs_ptr_list permission_denied;
    bs_ptr_list read_error;
    bs_ptr_list unmapped;
    bs_ptr_list source_errors; /* one sentence per source that couldn't be asked */
    size_t checked;            /* files opened so far (progress) */
    /* Called every BS_FILE_CHECK_PROGRESS_EVERY files while it runs (the
     * CLI prints a line, so a long run on a real library isn't silent);
     * NULL = none. */
    void (*progress)(void *ctx, size_t checked);
    void *progress_ctx;
} bs_file_check;

/* `progress` (may be NULL) is called with the running count every
 * BS_FILE_CHECK_PROGRESS_EVERY files. */
void bs_file_check_run(const bs_config *config, const bs_fs_port *fs, const bs_http_port *http,
                       void (*progress)(void *ctx, size_t checked), void *progress_ctx, bs_file_check *out);
void bs_file_check_clear(bs_file_check *check);
/* Files that failed (not counting unmapped ones). */
size_t bs_file_check_failures(const bs_file_check *check);

#endif
