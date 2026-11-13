/* test_osfile.c's OS calls on Windows; see osfile_test_os.h. */
#include "osfile_test_os.h"

#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "osfile/osfile_win32.h"

char *osfile_test_temp_dir(void)
{
    static unsigned counter;
    wchar_t base[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, base);
    if (n == 0 || n > MAX_PATH) {
        fprintf(stderr, "GetTempPathW failed\n");
        exit(99);
    }
    for (int attempt = 0; attempt < 100; attempt++) {
        wchar_t dir[MAX_PATH + 64];
        swprintf(dir, sizeof dir / sizeof *dir, L"%lsbs-osfile-%lu-%u", base, (unsigned long)GetCurrentProcessId(),
                 counter++);
        if (CreateDirectoryW(dir, NULL)) {
            char *out = bs_win32_utf8(dir);
            for (char *p = out; *p; p++)
                if (*p == '\\')
                    *p = '/';
            return out;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
    fprintf(stderr, "can't make a temp folder\n");
    exit(99);
}

/* Deletes a folder and everything in it, by its wide path. */
static void remove_tree(const wchar_t *wdir)
{
    size_t len = wcslen(wdir);
    wchar_t *pattern = malloc((len + 3) * sizeof *pattern);
    swprintf(pattern, len + 3, L"%ls\\*", wdir);
    WIN32_FIND_DATAW e;
    HANDLE h = FindFirstFileW(pattern, &e);
    free(pattern);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(e.cFileName, L".") == 0 || wcscmp(e.cFileName, L"..") == 0)
                continue;
            size_t plen = len + wcslen(e.cFileName) + 2;
            wchar_t *path = malloc(plen * sizeof *path);
            swprintf(path, plen, L"%ls\\%ls", wdir, e.cFileName);
            if (e.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                remove_tree(path);
            else
                DeleteFileW(path);
            free(path);
        } while (FindNextFileW(h, &e));
        FindClose(h);
    }
    RemoveDirectoryW(wdir);
}

void osfile_test_remove_dir(const char *dir)
{
    /* Through bs_win32_wide_path, so the long form reaches deep trees. */
    wchar_t *w = bs_win32_wide_path(dir);
    size_t len = wcslen(w);
    wchar_t *lf = malloc((len + 5) * sizeof *lf);
    swprintf(lf, len + 5, L"%ls%ls", wcsncmp(w, L"\\\\?\\", 4) == 0 ? L"" : L"\\\\?\\", w);
    remove_tree(lf);
    free(lf);
    free(w);
}

int osfile_test_count_entries(const char *dir)
{
    size_t len = strlen(dir) + 3;
    char *pattern = malloc(len);
    snprintf(pattern, len, "%s/*", dir);
    wchar_t *w = bs_win32_wide_path(pattern);
    free(pattern);
    WIN32_FIND_DATAW e;
    HANDLE h = FindFirstFileW(w, &e);
    free(w);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    int n = 0;
    do {
        if (wcscmp(e.cFileName, L".") != 0 && wcscmp(e.cFileName, L"..") != 0)
            n++;
    } while (FindNextFileW(h, &e));
    FindClose(h);
    return n;
}

bool osfile_test_replace_over_open_files(void) { return false; }

bool osfile_test_inheritable(FILE *f)
{
    DWORD flags = 0;
    if (!GetHandleInformation((HANDLE)_get_osfhandle(_fileno(f)), &flags))
        return true; /* can't tell: count it as a failure */
    return flags & HANDLE_FLAG_INHERIT;
}

bool osfile_test_make_old(const char *path, int seconds)
{
    wchar_t *wide = bs_win32_wide_path(path);
    HANDLE h = CreateFileW(wide, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, 0, NULL);
    free(wide);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER t = {.LowPart = now.dwLowDateTime, .HighPart = now.dwHighDateTime};
    t.QuadPart -= (ULONGLONG)seconds * 10000000ull;
    FILETIME old = {.dwLowDateTime = t.LowPart, .dwHighDateTime = t.HighPart};
    bool ok = SetFileTime(h, NULL, NULL, &old);
    CloseHandle(h);
    return ok;
}
