/*
 * The `bigscreen` entry on Windows: wmain, so the arguments arrive as
 * UTF-16 whatever the code page, converted here to the UTF-8 the rest of
 * bigscreen uses. A plain launch takes the single instance first
 * (platform/instance.h): a second launch raises the running window and
 * exits 0. There is no Supervisor on Windows (ADR 0011), and the CLI
 * subcommands never take the lock. bigscreen.exe is a GUI-subsystem exe:
 * from a console it is run through bigscreen.com (launcher_win32.c),
 * which hands it pipes for stdout and stderr.
 *
 * DLL loading is hardened first, before anything initialises SDL: DLLs
 * loaded at run time (SDL's xinput1_4, hid and dinput8; libmpv's d3d11,
 * dxgi and mfplat) come only from the exe's folder and System32, never
 * the current folder or PATH. Imports resolved at load time (SDL3.dll,
 * libmpv-2.dll beside the exe) are unaffected (wayfinder ticket "Zip
 * layout and DLL loading").
 *
 * Then a crash is made to end the process at once (ADR 0011): no "has
 * stopped working" dialog from Windows Error Reporting, which would hold
 * the process alive, and with it the switched Display mode, behind a
 * dialog nobody at the TV can see. A failed assertion or abort() in the
 * exe or in libmpv ends it the same way, with no message box. Windows
 * puts the mode back when the process ends, and the next start's backstop
 * deletes the marker. No minidump or crash handler.
 */
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>
#include <werapi.h>

#include <SDL3/SDL_hints.h>

#include "cli/cli.h"
#include "platform/instance.h"

/* A crash ends the process with no dialog: neither the old error box nor
 * WER's UI. The error mode is per process; the old flags are kept.
 *
 * A failed assert() or an abort() is not a crash to Windows: in a
 * GUI-subsystem exe the UCRT shows an "Assertion failed!" or "abort() has
 * been called" message box, and libmpv-2.dll shares this exe's UCRT. So
 * the CRT writes those to stderr instead (the log's pipe from bigscreen.com,
 * or nowhere) and ends the process. SDL's own assertion handler shows a
 * message box too; told to abort, it ends the process. (DC-3; checked by
 * test_cli_lifecycle_win32 with crash.exe --assert and --sdl-assert.) */
static void crash_quietly(void)
{
    SetErrorMode(GetErrorMode() | SEM_NOGPFAULTERRORBOX);
    HRESULT hr = WerSetFlags(WER_FAULT_REPORTING_NO_UI);
    if (FAILED(hr))
        bs_instance_say("warn", "WerSetFlags failed (0x%08lx): a crash may wait behind an error dialog",
                        (unsigned long)hr);
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG);
    SDL_SetHint(SDL_HINT_ASSERT, "abort");
}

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
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
        bs_instance_say("warn", "SetDefaultDllDirectories failed (Windows error %lu): DLLs may load from the "
                                "current folder or PATH",
                        GetLastError());
    crash_quietly();
    /* stdout is a pipe from bigscreen.com or a file, which the CRT buffers
     * whole until exit (it has no line buffering), so the first-launch
     * sentence or a long --check would show only at the end. Unbuffered,
     * each printf is one write. stderr is unbuffered already. */
    setvbuf(stdout, NULL, _IONBF, 0);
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
