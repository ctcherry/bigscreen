/*
 * The `bigscreen` entry on Windows: wmain, so the arguments arrive as
 * UTF-16 whatever the code page, converted here to the UTF-8 the rest of
 * bigscreen uses. No Supervisor on Windows (ADR 0011); single instance
 * comes with ticket 12. bigscreen.exe is a GUI-subsystem exe: from a
 * console it is run through bigscreen.com (launcher_win32.c), which hands
 * it pipes for stdout and stderr.
 */
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

#include "cli/cli.h"

/* UTF-16 to UTF-8; NULL if it isn't valid UTF-16. */
static char *utf8_of(const wchar_t *text)
{
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    if (n <= 0)
        return NULL;
    char *out = malloc((size_t)n);
    if (out)
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, out, n, NULL, NULL);
    return out;
}

int wmain(int argc, wchar_t **wargv)
{
    char **argv = calloc((size_t)argc + 1, sizeof *argv);
    if (!argv)
        return BS_EXIT_FAILED;
    for (int i = 0; i < argc; i++) {
        argv[i] = utf8_of(wargv[i]);
        if (!argv[i]) {
            fwprintf(stderr, L"bigscreen: argument %d isn't valid Unicode.\n", i);
            return BS_EXIT_USAGE;
        }
    }
    int rc = bs_cli_main(argc, argv);
    for (int i = 0; i < argc; i++)
        free(argv[i]);
    free(argv);
    return rc;
}
