/*
 * The Win32 edge, shared by osfile_win32.c and the Win32 ports
 * (src/platform/fs_win32.c): UTF-8 '/' paths in, UTF-16 '\' paths out, and
 * Win32 error codes as the errno values the core classifies (ports.h).
 * Windows-only; include it only from _win32 files.
 */
#ifndef BS_OSFILE_WIN32_H
#define BS_OSFILE_WIN32_H

#include <stdbool.h>
#include <wchar.h>

/* A path for the W APIs: UTF-8 to UTF-16 with every '/' a '\'. A path
 * near or over MAX_PATH is made absolute and given the \\?\ form
 * (\\?\UNC\server\share\... for UNC), so long paths work. malloc'd; NULL
 * with errno EINVAL for a path that isn't valid UTF-8. */
wchar_t *bs_win32_wide_path(const char *path);

/* The other way, for a path Windows gives back (GetModuleFileNameW): a
 * UTF-8 path with its \\?\ long form dropped, \\?\C:\... to C:\... and
 * \\?\UNC\server\share\... to \\server\share\...; any other path copied
 * as it is. malloc'd. Pure. */
char *bs_win32_short_form(const char *path);

/* UTF-16 to UTF-8 (a file name from FindFirstFileW). malloc'd; NULL with
 * errno EINVAL if it can't be converted. */
char *bs_win32_utf8(const wchar_t *text);

/* Not an errno: Windows couldn't sign in to a share's server
 * (ERROR_LOGON_FAILURE and the like). Far above every errno value; the fs
 * port's BS_FS_ESIGNIN (core/ports.h) is the same number. */
#define BS_WIN32_ESIGNIN 31326

/* A Win32 error code (GetLastError) as an errno value, so the core's
 * reasons work unchanged:
 *   not found          ENOENT (ENOTDIR for "not a folder"), and a share
 *                      the server doesn't have (ERROR_BAD_NET_NAME)
 *   permission denied  EACCES
 *   sign-in failed     BS_WIN32_ESIGNIN (ERROR_LOGON_FAILURE, ...)
 *   unreachable share  EHOSTUNREACH (ERROR_BAD_NETPATH,
 *                      ERROR_NETNAME_DELETED and the like)
 *   read error         EIO, and anything not listed
 * plus a few the platform tells apart (EEXIST, ENOSPC, ENAMETOOLONG, ...).
 * Pure: a table, tested on its own. */
int bs_win32_errno(unsigned long code);

/* The account this process runs as (its token's user SID, a PSID), read
 * once. NULL if it can't be read. */
const void *bs_win32_user_sid(void);

/* The security descriptor (a PSECURITY_DESCRIPTOR) for what bigscreen
 * creates private, the Windows form of mode 0600/0700: a protected DACL
 * (no inheritance from the parent) giving full control to the current
 * user, SYSTEM and Administrators only; `folder` makes it inheritable by
 * what is created inside. Built once and kept. NULL if it can't be built,
 * and the parent's ACL then applies. */
void *bs_win32_private_sd(bool folder);

#endif
