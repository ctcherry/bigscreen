/*
 * Is a file readable by others, on Windows? The DACL classifier behind
 * fs_win32's bs_fs_stat.others_can_read (spec: Config permissions).
 * Windows-only; include it only from _win32 files.
 */
#ifndef BS_DACL_WIN32_H
#define BS_DACL_WIN32_H

#include <stdbool.h>
#include <wchar.h>

/* True when any allow entry that applies to the object itself grants
 * FILE_READ_DATA, GENERIC_READ or GENERIC_ALL to anyone other than `user`,
 * `owner` (either may be NULL), SYSTEM or Administrators. No DACL
 * (`present` false) or a NULL DACL counts as readable. Deny entries are
 * ignored, so it may warn when a deny would have stopped the read, but it
 * never misses one; inherit-only entries (for what is created inside a
 * folder) don't apply to the object, so they don't count. `dacl` is a
 * PACL, the SIDs PSIDs. Pure: no system calls but SID comparison. */
bool bs_dacl_others_can_read(bool present, const void *dacl, const void *user, const void *owner);

/* The same for a security descriptor written in SDDL (its O: part is the
 * owner) and a user SID string ("S-1-5-21-..."), for tests: 1 readable,
 * 0 not, -1 if either can't be parsed. */
int bs_dacl_sddl_others_can_read(const char *sddl, const char *user);

/* The real file's: false when its security info can't be read, so there is
 * no warning then. */
bool bs_dacl_file_others_can_read(const wchar_t *path);

#endif
