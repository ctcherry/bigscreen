/*
 * A plain launch's surroundings on Windows (app_os.h). Single instance is
 * here (platform/instance.h, ADR 0011): main_win32.c took the mutex, and
 * this registers the window class a second launch looks for and listens
 * for raise requests. The rest is a stub for now: the window and libmpv
 * come with ticket 15, which hands its HWND to the listener
 * (bs_instance_win32_set_window) and acts on bs_instance_take, and the
 * Display and `display-modes` with ticket 14. Until then a launch runs the
 * startup checks and opens the core as on Linux, then says the window
 * isn't in this build yet and exits 1 (the same "couldn't open its window"
 * ending as Linux with no display).
 */
#include "cli/app_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

#define SDL_MAIN_HANDLED
#define SDL_MAIN_NOIMPL
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "cli/cli.h"
#include "core/log.h"
#include "core/util.h"
#include "platform/instance.h"
#include "platform/instance_win32.h"

struct bs_app_os {
    bool registered; /* SDL_RegisterApp, undone in bs_app_os_free */
};

bs_app_os *bs_app_os_start(const bs_paths *paths)
{
    (void)paths;
    bs_app_os *os = bs_xcalloc(1, sizeof *os);
    /* The window class a second launch finds the window by, registered
     * before SDL_Init so SDL's window gets it (CS_OWNDC for GL, as SDL's
     * own class). */
    char window_class[64];
    if (bs_instance_win32_window_class(window_class, sizeof window_class)) {
        os->registered = SDL_RegisterApp(window_class, CS_BYTEALIGNCLIENT | CS_OWNDC, NULL);
        if (!os->registered)
            BS_LOG_W("app", "can't register the window class %s (%s); a second launch won't raise this one",
                     window_class, SDL_GetError());
    }
    /* With the single-instance lock: second launches ask this window to
     * raise, once it is open. */
    bs_instance_listen_start();
    return os;
}

void bs_app_os_add_ports(bs_app_os *os, const char *font_dir, bs_ports *ports)
{
    (void)os;
    (void)font_dir;
    ports->player = NULL;
    ports->display = NULL;
}

int bs_app_os_run_window(bs_app_os *os, bs_core *core, const bs_app_window *window)
{
    (void)os;
    (void)core;
    (void)window;
    const char *msg = "bigscreen couldn't open its window: the window isn't available in this Windows build yet. "
                      "The commands (--check, --check --files, paths, keys) work.";
    BS_LOG_E("app", "%s", msg);
    printf("%s\n", msg);
    return BS_EXIT_FAILED;
}

/* No Display to put back yet (ticket 14): stop listening and let go of the
 * mutex, so a relaunch starts fresh while the teardown finishes. */
void bs_app_os_closing(bs_app_os *os)
{
    (void)os;
    BS_LOG_D("app", "closing: letting go of the single-instance mutex");
    bs_instance_closing(NULL, NULL);
}

void bs_app_os_free(bs_app_os *os)
{
    if (!os)
        return;
    bs_instance_listen_stop(); /* an early return left it running */
    if (os->registered)
        SDL_UnregisterApp();
    free(os);
}

int bs_app_os_display_modes(const bs_paths *paths)
{
    (void)paths;
    printf("bigscreen display-modes isn't available in this Windows build yet.\n");
    return BS_EXIT_FAILED;
}
