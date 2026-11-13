/* The process's environment (environ_os.h): GetEnvironmentStringsW, each
 * string converted to UTF-8. */
#include "platform/environ_os.h"

#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

#include "core/util.h"
#include "osfile/osfile_win32.h"

char **bs_environ_list(size_t *n)
{
    *n = 0;
    wchar_t *block = GetEnvironmentStringsW();
    if (!block)
        return NULL;
    size_t count = 0;
    for (const wchar_t *p = block; *p; p += wcslen(p) + 1)
        count++;
    char **list = count ? bs_xcalloc(count, sizeof *list) : NULL;
    size_t got = 0;
    for (const wchar_t *p = block; *p && got < count; p += wcslen(p) + 1) {
        if (*p == L'=') /* the per-drive "=C:=C:\..." entries */
            continue;
        char *s = bs_win32_utf8(p);
        if (s)
            list[got++] = s;
    }
    FreeEnvironmentStringsW(block);
    *n = got;
    return list;
}

void bs_environ_free(char **list, size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(list[i]);
    free(list);
}
