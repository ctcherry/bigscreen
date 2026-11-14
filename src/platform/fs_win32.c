/*
 * The real filesystem port on Windows: W APIs, with UTF-8 '/' paths turned
 * into UTF-16 '\' paths at the edge and Win32 errors turned into the errno
 * values the core classifies (osfile_win32.h).
 */
#include "platform/platform.h"

#include <errno.h>
#include <io.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "core/util.h"
#include "osfile/osfile.h"
#include "osfile/osfile_win32.h"
#include "platform/dacl_win32.h"
#include "platform/fs_probe.h"

#define MAX_SMALL_FILE (4 * 1024 * 1024)

_Static_assert(BS_FS_ESIGNIN == BS_WIN32_ESIGNIN, "the fs port and osfile disagree on the sign-in code");

static int last_error(void) { return bs_win32_errno(GetLastError()); }

static int fs_stat(void *self, const char *path, bs_fs_stat *out)
{
    wchar_t *w = bs_win32_wide_path(path);
    if (!w)
        return errno;
    WIN32_FILE_ATTRIBUTE_DATA data;
    bool ok = GetFileAttributesExW(w, GetFileExInfoStandard, &data);
    int err = ok ? 0 : last_error();
    if (err) {
        free(w);
        return err;
    }
    bool dir = data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
    *out = (bs_fs_stat){
        .is_dir = dir,
        .size = dir ? 0 : (int64_t)(((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow),
        /* Only files are asked about (the config and key files), and the
         * DACL is one more round trip on a share, so folders skip it. */
        .others_can_read = !dir && bs_dacl_file_others_can_read(w),
    };
    free(w);
    return 0;
}

/* Reads go through the handle osfile opened, with ReadFile, so a failing
 * read (a share that dropped) reports its own Win32 error. */
static HANDLE handle_of(FILE *f) { return (HANDLE)_get_osfhandle(_fileno(f)); }

static int read_some(FILE *f, char *buf, size_t want, size_t *got)
{
    DWORD n = 0;
    if (!ReadFile(handle_of(f), buf, (DWORD)want, &n, NULL))
        return last_error();
    *got = n;
    return 0;
}

static int fs_read_file(void *self, const char *path, char **data, size_t *len)
{
    FILE *f = bs_osfile_open_read(path);
    if (!f)
        return errno;
    size_t cap = 4096, used = 0;
    char *buf = bs_xmalloc(cap + 1);
    int err = 0;
    for (;;) {
        if (used == cap) {
            if (cap >= MAX_SMALL_FILE) {
                err = EFBIG;
                break;
            }
            cap *= 2;
            buf = bs_xrealloc(buf, cap + 1);
        }
        size_t n = 0;
        err = read_some(f, buf + used, cap - used, &n);
        if (err || n == 0)
            break;
        used += n;
    }
    fclose(f);
    if (err) {
        free(buf);
        return err;
    }
    buf[used] = '\0';
    *data = buf;
    *len = used;
    return 0;
}

/* 0600 gets the private DACL (bs_osfile_create_new). */
static int fs_create_file(void *self, const char *path, const char *data, size_t len, unsigned mode)
{
    FILE *f = bs_osfile_create_new(path, mode);
    if (!f)
        return errno;
    int err = 0;
    errno = 0;
    if (len && fwrite(data, 1, len, f) != len)
        err = errno ? errno : EIO;
    if (fclose(f) != 0 && !err)
        err = errno ? errno : EIO;
    if (err)
        bs_osfile_remove(path);
    return err;
}

static bool is_sep(char c) { return c == '/' || c == '\\'; }

static bool is_dir(const wchar_t *w)
{
    DWORD a = GetFileAttributesW(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

/* Creates one folder; fine if it is already there. `sd` (may be NULL) is
 * the new folder's security descriptor. */
static int make_dir(const char *path, void *sd)
{
    wchar_t *w = bs_win32_wide_path(path);
    if (!w)
        return errno;
    int err = 0;
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .lpSecurityDescriptor = sd, .bInheritHandle = FALSE};
    if (!CreateDirectoryW(w, sd ? &sa : NULL)) {
        DWORD code = GetLastError();
        /* Some servers answer "access denied" for a folder that exists. */
        if (!is_dir(w))
            err = code == ERROR_ALREADY_EXISTS ? ENOTDIR : bs_win32_errno(code);
    }
    free(w);
    return err;
}

/* A mode with no group or other bits (0700) makes private folders (a
 * protected DACL: the current user, SYSTEM and Administrators); any other
 * mode inherits the parent's ACL. */
static int fs_make_dirs(void *self, const char *path, unsigned mode)
{
    void *sd = (mode & 077) ? NULL : bs_win32_private_sd(true);
    char *p = bs_xstrdup(path);
    int err = 0;
    /* Never create the root ("C:/", "//server/share", or "/" on the
     * current drive). */
    size_t root = bs_path_root_len(BS_PATH_WINDOWS, p);
    for (char *q = p + root;; q++) {
        if (*q && !is_sep(*q))
            continue;
        char saved = *q;
        *q = '\0';
        if (q > p + root && !is_sep(q[-1]))
            err = make_dir(p, sd);
        *q = saved;
        if (err || !saved)
            break;
    }
    if (!err) {
        bs_fs_stat st;
        err = fs_stat(NULL, p, &st);
        if (!err && !st.is_dir)
            err = ENOTDIR;
    }
    free(p);
    return err;
}

static atomic_uint probe_counter;

static int fs_probe_writable_dir(void *self, const char *path)
{
    for (int attempt = 0; attempt < 100; attempt++) {
        char *name = bs_xasprintf(".bigscreen-write-test-%lu-%u", (unsigned long)GetCurrentProcessId(),
                                  atomic_fetch_add(&probe_counter, 1));
        char *probe = bs_path_join(BS_PATH_WINDOWS, path, name);
        free(name);
        FILE *f = bs_osfile_create_new(probe, 0600);
        int err = f ? 0 : errno;
        if (f) {
            fclose(f);
            bs_osfile_remove(probe);
        }
        free(probe);
        if (err != EEXIST)
            return err;
    }
    return EEXIST;
}

static int fs_probe_readable(void *self, const char *path)
{
    FILE *f = bs_osfile_open_read(path);
    if (!f) {
        /* CreateFileW refuses a folder with access denied; POSIX says
         * EISDIR, and so does this, so the same mistake reads the same on
         * both OSes (PL-21). */
        int err = errno;
        bs_fs_stat st;
        if (err == EACCES && fs_stat(NULL, path, &st) == 0 && st.is_dir)
            err = EISDIR;
        return err;
    }
    char buf[4096];
    size_t n;
    int err = read_some(f, buf, sizeof buf, &n);
    fclose(f);
    return err;
}

static int fs_list_subdirs(void *self, const char *path, char ***names, size_t *count)
{
    *names = NULL;
    *count = 0;
    bs_fs_stat st;
    int err = fs_stat(NULL, path, &st);
    if (err)
        return err;
    if (!st.is_dir)
        return ENOTDIR;
    char *pattern = bs_path_join(BS_PATH_WINDOWS, path, "*");
    wchar_t *w = bs_win32_wide_path(pattern);
    free(pattern);
    if (!w)
        return errno;
    WIN32_FIND_DATAW e;
    HANDLE h = FindFirstFileExW(w, FindExInfoBasic, &e, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        return code == ERROR_FILE_NOT_FOUND ? 0 : bs_win32_errno(code);
    }
    size_t cap = 0;
    do {
        /* Folders only: no "." or "..", and no symbolic links, as fs_posix
         * skips symlinks. Other reparse points are listed: a DFS link or a
         * junction is how a share's namespace reaches its folders (PL-21).
         * FindExInfoBasic gives the tag in dwReserved0. */
        if (!(e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        if ((e.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && e.dwReserved0 == IO_REPARSE_TAG_SYMLINK)
            continue;
        if (wcscmp(e.cFileName, L".") == 0 || wcscmp(e.cFileName, L"..") == 0)
            continue;
        char *name = bs_win32_utf8(e.cFileName);
        if (!name)
            continue; /* not valid UTF-16: no path could name it anyway */
        if (*count == cap) {
            cap = cap ? cap * 2 : 16;
            *names = bs_xrealloc(*names, cap * sizeof **names);
        }
        (*names)[(*count)++] = name;
    } while (FindNextFileW(h, &e));
    DWORD code = GetLastError();
    FindClose(h);
    if (code == ERROR_NO_MORE_FILES)
        return 0;
    bs_fs_names_free(names, count); /* PL-14: an error lists nothing */
    return bs_win32_errno(code);
}

static const bs_fs_port win32_fs;

/* The start check on its own thread, over this port's members (fs_probe.c). */
static void fs_probe_start(void *self, const char *path, const char *share_root, uint64_t id)
{
    (void)self;
    bs_fs_probe_start(&win32_fs, path, share_root, id);
}

static const bs_fs_port win32_fs = {
    .self = NULL,
    .stat = fs_stat,
    .read_file = fs_read_file,
    .create_file = fs_create_file,
    .make_dirs = fs_make_dirs,
    .probe_writable_dir = fs_probe_writable_dir,
    .probe_readable = fs_probe_readable,
    .list_subdirs = fs_list_subdirs,
    .probe_start = fs_probe_start,
    .path_style = BS_PATH_WINDOWS,
};

const bs_fs_port *bs_win32_fs(void) { return &win32_fs; }
const bs_fs_port *bs_host_fs(void) { return &win32_fs; }
