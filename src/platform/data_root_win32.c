/*
 * Where shipped data sits on Windows: the exe's own folder (the zip is one
 * flat folder with fonts/ beside bigscreen.exe). There is no install-time
 * datadir.
 */
#include "platform/platform.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "core/util.h"
#include "osfile/osfile_win32.h"

char *bs_data_root_next_to_binary(void)
{
    /* Grows until the whole path fits (long paths can pass MAX_PATH). */
    DWORD cap = MAX_PATH;
    wchar_t *exe = NULL;
    for (;;) {
        exe = bs_xrealloc(exe, cap * sizeof *exe);
        DWORD n = GetModuleFileNameW(NULL, exe, cap);
        if (n == 0) {
            free(exe);
            return NULL;
        }
        if (n < cap)
            break;
        cap *= 2;
    }
    char *utf8 = bs_win32_utf8(exe);
    free(exe);
    if (!utf8)
        return NULL;
    /* "\\?\C:\..." when the loader used the long form: drop the prefix. */
    const char *start = strncmp(utf8, "\\\\?\\", 4) == 0 && utf8[5] == ':' ? utf8 + 4 : utf8;
    char *path = bs_path_internal(BS_PATH_WINDOWS, start);
    free(utf8);
    char *root = bs_path_dirname(BS_PATH_WINDOWS, path);
    free(path);
    return root;
}

const char *bs_data_root_installed(void) { return NULL; }
