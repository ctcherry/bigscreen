/*
 * A plain launch's surroundings on Windows (app_os.h): single instance
 * (platform/instance.h, ADR 0011), the Display Mode Switcher over the
 * Win32 backend (src/display/display_win32.h), libmpv and the Displays
 * `display-modes` lists.
 * main_win32.c took the mutex; this registers the window class a second
 * launch looks for and listens for raise requests. The window (src/ui/,
 * app_window.c) hands its HWND to the listener while it is open
 * (raise_win32.c), so a second launch runs the same restore and raise as
 * on Linux.
 *
 * Log off and shut down (ADR 0011): SDL3 drops WM_QUERYENDSESSION and
 * WM_ENDSESSION, so the same subclass takes them. bigscreen never blocks
 * the session's end (no ShutdownBlockReasonCreate), and WM_ENDSESSION
 * saves the Resume Point and puts the Display back before it returns
 * (session_ending). WM_CLOSE (Alt+F4, End task, taskkill) is untouched:
 * SDL makes it SDL_EVENT_QUIT and the window closes as on Linux.
 */
#include "cli/app_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define SDL_MAIN_HANDLED
#define SDL_MAIN_NOIMPL
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "cli/cli.h"
#include "core/log.h"
#include "core/util.h"
#include "display/display_win32.h"
#include "platform/display_port.h"
#include "platform/instance.h"
#include "platform/instance_win32.h"
#include "platform/switches.h"
#include "ui/mono.h"
#include "ui/player_mpv.h"
#include "ui/ui.h"

/* SDL_RegisterApp's class, undone in bs_app_os_free (one plain launch a
 * process). */
static bool registered;

/* WM_ENDSESSION: the session is ending, and Windows may end the process
 * as soon as this returns. Stop playback (the Resume Point is saved), then
 * the closing order: stop listening, put the Display back, let go of the
 * mutex. The loop then quits as if the window had closed, if it gets the
 * time. If the message came inside a call into the core (a mode switch),
 * stopping playback waits for that call to return (bs_ui_end_session);
 * the Display is put back here all the same. */
static void session_ending(void *ctx)
{
    bs_app_os *os = ctx;
    BS_LOG_I("app", "the session is ending (sign-out or shutdown): saving the Resume Point and putting the "
                    "Display back");
    if (!bs_ui_end_session())
        BS_LOG_D("app", "session end: no window open, so nothing is playing");
    bs_app_os_closing(os);
    BS_LOG_I("app", "session end: done, Windows may end bigscreen now");
}

bs_app_os *bs_app_os_start(const bs_paths *paths)
{
    bs_app_os *os = bs_xcalloc(1, sizeof *os);
    double t0 = bs_mono_ms();
    /* The window class a second launch finds the window by, registered
     * before SDL_Init so SDL's window gets it (CS_OWNDC for GL, as SDL's
     * own class). */
    char window_class[64];
    if (bs_instance_win32_window_class(window_class, sizeof window_class)) {
        registered = SDL_RegisterApp(window_class, CS_BYTEALIGNCLIENT | CS_OWNDC, NULL);
        if (!registered)
            BS_LOG_W("app", "can't register the window class %s (%s); a second launch won't raise this one",
                     window_class, SDL_GetError());
    }
    double t1 = bs_mono_ms();
    /* With the single-instance lock: second launches ask this window to
     * raise, once it is open. Both stay on this thread: the window class
     * must be registered before SDL_Init, and the listener subclasses the
     * window from the thread that owns it (bs_ui_raise_attach). */
    bs_instance_listen_start();
    /* With or without the lock: never block the session's end, and save
     * and restore before it. */
    bs_instance_win32_on_session_end(session_ending, os);
    double t2 = bs_mono_ms();
    /* The Display Mode Switcher. It puts back a mode a killed run left
     * switched (the backstop, ADR 0011): with a marker, here, before the
     * window; without one, it opens on its own thread beside SDL, the
     * window and GL (its Display reads took ~100 ms on winbox), and the
     * loop takes it over before the first frame. Dev: $BIGSCREEN_OUTPUT
     * names the Display to switch. */
    os->display = bs_display_adapter_create_beside(paths->dirs.cache, bs_switch_text("BIGSCREEN_OUTPUT"));
    BS_LOG_I("app", "display and instance, ms: the window class %.1f, the raise listener %.1f, the Display "
                    "adapter %.1f",
             t1 - t0, t2 - t1, bs_mono_ms() - t2);
    return os;
}

void bs_app_os_add_ports(bs_app_os *os, const char *font_dir, bs_ports *ports)
{
    /* libmpv starts on the first Play, inside the window (player_mpv.h).
     * Plain WGL has no zero-copy d3d11va interop, so frames are decoded on
     * the GPU and copied back (ADR 0005's amendment): exactly d3d11va-copy,
     * not auto-copy, so every machine's log reads the same. */
    os->player = bs_mpv_player_create(font_dir, "d3d11va-copy");
    ports->player = os->player ? bs_mpv_player_port(os->player) : NULL;
    ports->display = os->display ? bs_display_adapter_port(os->display) : NULL;
}

void bs_app_os_free(bs_app_os *os)
{
    if (!os)
        return;
    bs_instance_win32_on_session_end(NULL, NULL);
    bs_mpv_player_destroy(os->player);
    bs_instance_listen_stop(); /* an early return left it running */
    bs_display_adapter_destroy(os->display); /* puts back a mode still switched */
    if (registered)
        SDL_UnregisterApp();
    registered = false;
    free(os);
}

/* `display-modes`' Displays (display_modes.c prints them). Until the
 * window opens, the default is the primary Display: the one it opens on. */
void bs_app_os_list_displays(bs_display_listing *out)
{
    *out = (bs_display_listing){0};
    snprintf(out->backend, sizeof out->backend, "%s",
             "Windows (ChangeDisplaySettingsExW, exact rates from QueryDisplayConfig)");
    bs_display_win32_list list;
    bs_display_win32_list_read(&list);
    const char *wanted = bs_switch_text("BIGSCREEN_OUTPUT");
    const bs_display_win32 *chosen = bs_display_win32_find(&list, wanted);
    for (size_t i = 0; i < list.count; i++) {
        const bs_display_win32 *d = &list.items[i];
        bs_display_listed *l = bs_display_listing_add(out, d->modes, d->mode_count);
        snprintf(l->heading, sizeof l->heading, "%s (%s on %s)%s, now %dx%d @ %.3f Hz", d->name, d->device,
                 d->adapter, d->primary ? ", primary" : "", (int)d->current.width, (int)d->current.height,
                 d->current.refresh_mhz / 1000.0);
        l->chosen = d == chosen;
        l->current = d->current_index;
        l->now = d->current;
    }
    if (!list.count)
        snprintf(out->notes[0], sizeof out->notes[0], "No Displays listed: bigscreen plays at the current rate.");
    else if (!chosen)
        snprintf(out->notes[0], sizeof out->notes[0], "No Display called \"%s\" (BIGSCREEN_OUTPUT).", wanted);
    bs_display_win32_list_free(&list);
}
