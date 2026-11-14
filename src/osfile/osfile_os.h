/*
 * The few per-OS calls the shared osfile files (osfile_temp.c) need,
 * private to src/osfile/: osfile_posix.c and osfile_win32.c.
 */
#ifndef BS_OSFILE_OS_H
#define BS_OSFILE_OS_H

#include <stdint.h>

/* Now, in bs_osfile_entry's mtime units. */
int64_t bs_osfile_os_mtime_now(void);
/* How many of those units make a second. */
int64_t bs_osfile_os_mtime_per_s(void);

#endif
