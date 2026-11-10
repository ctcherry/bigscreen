/*
 * The core test harness's OS calls on Windows; see harness_os.h. The fake
 * fs wraps the real Win32 fs port (src/platform/fs_win32.c). The temp tree
 * is the harness's own, with an ASCII name, so the UCRT's narrow _mkdir is
 * enough to make it.
 */
#include "harness_os.h"

#include <direct.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "core/util.h"
#include "osfile/osfile_win32.h"
#include "platform/platform.h"

/* ---- Temp tree ------------------------------------------------------------- */

static unsigned temp_counter;

char *harness_os_temp_root(void)
{
    char base[MAX_PATH + 1];
    DWORD n = GetTempPathA(sizeof base, base);
    if (n == 0 || n > MAX_PATH) {
        fprintf(stderr, "GetTempPathA failed\n");
        exit(99); /* Meson treats 99 as a hard error */
    }
    for (char *p = base; *p; p++)
        if (*p == '\\')
            *p = '/';
    /* The tree is named without its drive ("/users/.../Temp/..."), and
     * that drive is made current so Windows resolves the name there. The
     * core tests run the core in the posix path style (the fake fs's
     * default), so their paths must start with '/', and the paths they
     * expect in messages are spelled that way. The windows style is
     * tested through fake_fs_windows, which maps "C:/..." and UNC paths
     * into this tree. fs_win32 takes a drive-less path as Windows does. */
    const char *rooted = base;
    if (base[0] && base[1] == ':' && base[2] == '/') {
        char drive[4] = {base[0], ':', '\\', '\0'};
        if (!SetCurrentDirectoryA(drive)) {
            fprintf(stderr, "SetCurrentDirectoryA %s failed\n", drive);
            exit(99);
        }
        rooted = base + 2;
    }
    for (int attempt = 0; attempt < 100; attempt++) {
        char *root = bs_xasprintf("%sbigscreen-test-%lu-%u", rooted, (unsigned long)GetCurrentProcessId(),
                                  temp_counter++);
        if (_mkdir(root) == 0)
            return root;
        int err = errno;
        free(root);
        if (err != EEXIST)
            break;
    }
    perror("temp root");
    exit(99);
}

/* Wide calls, so the UTF-8 names tests write are found and deleted too. */
static void remove_tree(const wchar_t *dir)
{
    size_t len = wcslen(dir);
    wchar_t *pattern = bs_xmalloc((len + 3) * sizeof *pattern);
    swprintf(pattern, len + 3, L"%ls\\*", dir);
    WIN32_FIND_DATAW e;
    HANDLE h = FindFirstFileW(pattern, &e);
    free(pattern);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(e.cFileName, L".") == 0 || wcscmp(e.cFileName, L"..") == 0)
                continue;
            size_t plen = len + wcslen(e.cFileName) + 2;
            wchar_t *path = bs_xmalloc(plen * sizeof *path);
            swprintf(path, plen, L"%ls\\%ls", dir, e.cFileName);
            if (e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                remove_tree(path);
            else
                DeleteFileW(path);
            free(path);
        } while (FindNextFileW(h, &e));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

void harness_os_remove_tree(const char *root)
{
    wchar_t *w = bs_win32_wide_path(root);
    if (w)
        remove_tree(w);
    free(w);
}

/* Windows files have no group/other bits: fs_win32 reports owner-only
 * modes, and the permission tests wait for the DACL check (ticket 06). */
bool harness_os_set_mode(const char *path, unsigned mode)
{
    (void)path;
    (void)mode;
    return true;
}

bool harness_os_unix_modes(void) { return false; }

const bs_fs_port *harness_os_real_fs(void) { return bs_win32_fs(); }
