/*
 * The `bigscreen` entry on Windows: wmain, so the arguments arrive as
 * UTF-16 whatever the code page, converted here to the UTF-8 the rest of
 * bigscreen uses. A plain launch takes the single instance first
 * (platform/instance.h): a second launch raises the running window and
 * exits 0. There is no Supervisor on Windows (ADR 0011), and the CLI
 * subcommands never take the lock. bigscreen.exe is a GUI-subsystem exe:
 * from a console it is run through bigscreen.com (launcher_win32.c),
 * which hands it pipes for stdout and stderr.
 */
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

#include "cli/cli.h"
#include "platform/instance.h"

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
    int rc = -1;
    if (bs_instance_is_launch(argc, argv))
        rc = bs_instance_acquire(); /* >= 0: a second launch */
    if (rc < 0)
        rc = bs_cli_main(argc, argv);
    for (int i = 0; i < argc; i++)
        free(argv[i]);
    free(argv);
    return rc;
}
