/*
 * Where `bigscreen paths` looks for the Media Share (spec, module 17), per
 * OS: share_roots_linux.c and share_roots_win32.c. The policy (merging
 * duplicates by UNC, the order, the search) is the core's, in
 * path_suggest.c; this only lists candidates.
 */
#ifndef BS_SHARE_ROOTS_OS_H
#define BS_SHARE_ROOTS_OS_H

#include <stddef.h>

#include "core/path_suggest.h"

/* The candidate roots when --share-root is omitted, appended to `out`.
 * `hosts` are the Catalog Sources' hosts (bs_path_suggest_hosts).
 *   Linux:   /var/mnt.
 *   Windows: the network drives (connected ones, then remembered ones)
 *            with their UNC paths, then the disk shares on each host (a
 *            host given as an IP by its reverse-lookup name first).
 *            Local fixed drives are never listed. */
void bs_share_roots_os_find(const char *const *hosts, size_t host_count, bs_share_roots *out);

/* --share-root as given (the core's form), appended to `out`. On Windows a
 * mapped drive letter ("Z:" or "Z:/") becomes its UNC path, labelled with
 * the letter; anything else is a folder searched as it is. Marked given,
 * so one that can't be opened is a problem, not a skip. */
void bs_share_roots_os_given(const char *path, bs_share_roots *out);

#endif
