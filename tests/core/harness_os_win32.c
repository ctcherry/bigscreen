/*
 * The core test harness's OS calls on Windows; see harness_os.h. The fake
 * fs wraps the real Win32 fs port (src/platform/fs_win32.c). The temp tree
 * is found and made through the wide calls and named in UTF-8, as the fs
 * port takes it, so a TEMP with a non-ASCII name (an account named "Zoë")
 * works whatever the ANSI code page.
 */
#include "harness_os.h"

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
    wchar_t wbase[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, wbase);
    if (n == 0 || n > MAX_PATH) {
        fprintf(stderr, "GetTempPathW failed\n");
        exit(99); /* Meson treats 99 as a hard error */
    }
    char *base = bs_win32_utf8(wbase);
    if (!base) {
        fprintf(stderr, "temp path isn't UTF-16\n");
        exit(99);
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
        wchar_t drive[4] = {wbase[0], L':', L'\\', L'\0'};
        if (!SetCurrentDirectoryW(drive)) {
            fprintf(stderr, "SetCurrentDirectoryW %c: failed\n", base[0]);
            exit(99);
        }
        rooted = base + 2;
    }
    DWORD err = 0;
    for (int attempt = 0; attempt < 100; attempt++) {
        char *root = bs_xasprintf("%sbigscreen-test-%lu-%u", rooted, (unsigned long)GetCurrentProcessId(),
                                  temp_counter++);
        wchar_t *w = bs_win32_wide_path(root);
        BOOL made = w && CreateDirectoryW(w, NULL);
        err = w ? GetLastError() : ERROR_INVALID_NAME;
        free(w);
        if (made) {
            free(base);
            return root;
        }
        free(root);
        if (err != ERROR_ALREADY_EXISTS)
            break;
    }
    fprintf(stderr, "temp root: Win32 error %lu\n", (unsigned long)err);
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

/* Windows files have no mode bits; who may read them is their DACL. The
 * permission tests use fake_fs_readable_by_others instead. */
bool harness_os_set_mode(const char *path, unsigned mode)
{
    (void)path;
    (void)mode;
    return true;
}

const bs_fs_port *harness_os_real_fs(void) { return bs_win32_fs(); }
