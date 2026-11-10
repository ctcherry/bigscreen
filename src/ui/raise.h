/*
 * Raising the window for a second launch (ticket 11). The single
 * instance's raise listener (platform/instance.h) wakes the loop; on wake
 * the loop calls bs_ui_raise_take, which restores a minimised window and
 * asks the OS to activate it:
 *
 *   - on Linux, with the second launch's xdg-activation token (KDE's
 *     launcher gives one to every app it starts), xdg_activation_v1.activate
 *     with that token on our own surface: KWin treats it as the launch it
 *     was, so it passes focus-stealing prevention at any level;
 *   - then, always, SDL_RaiseWindow, which asks for a token of its own.
 *     On Plasma 6.7 with the default focus-stealing prevention (Low) that
 *     alone raises the window, minimised or behind another; a bogus token
 *     on its own only marked it as wanting attention (ticket 11 Comments).
 *     On Windows it is SetForegroundWindow, which Windows allows because
 *     the second launch called AllowSetForegroundWindow for us (ADR 0011).
 *
 * The OS part is raise_os.h (raise_linux.c, raise_win32.c). On Windows
 * the request arrives as a window message, so the window is handed to the
 * listener while it is open (bs_ui_raise_attach).
 */
#ifndef BS_UI_RAISE_H
#define BS_UI_RAISE_H

#include <SDL3/SDL.h>

#include "platform/instance.h"

/* The window is open: raise requests may reach it (Windows subclasses it). */
void bs_ui_raise_attach(SDL_Window *window);
/* Before the window goes. */
void bs_ui_raise_detach(void);
/* Takes a pending raise request, if any, and acts on it. */
void bs_ui_raise_take(SDL_Window *window);

#endif
