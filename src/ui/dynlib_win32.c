/* Run-time libraries on Windows: LoadLibraryW, which searches as the load
 * time import did (the exe's folder first); see dynlib.h. */
#include "ui/dynlib.h"

#include <stdio.h>
#include <windows.h>

const char bs_dynlib_mpv_name[] = "libmpv-2.dll";

void *bs_dynlib_open(const char *name, char *why, size_t why_size)
{
    wchar_t wname[MAX_PATH];
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, MAX_PATH) <= 0) {
        snprintf(why, why_size, "bad name");
        return NULL;
    }
    HMODULE lib = LoadLibraryW(wname);
    if (!lib && why_size)
        snprintf(why, why_size, "LoadLibrary error %lu", (unsigned long)GetLastError());
    return (void *)lib;
}

bs_dynlib_fn bs_dynlib_sym(void *lib, const char *name)
{
    return (bs_dynlib_fn)(void (*)(void))GetProcAddress((HMODULE)lib, name);
}
