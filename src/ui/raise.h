/*
 * Raising the window for a second launch (ticket 11). The raise listener
 * (platform/raise_listener.h) wakes the loop; on wake the loop calls
 * bs_ui_raise_take, which restores a minimised window and asks the
 * compositor to activate it:
 *
 *   - with the second launch's xdg-activation token (KDE's launcher gives
 *     one to every app it starts), xdg_activation_v1.activate with that
 *     token on our own surface: KWin treats it as the launch it was, so it
 *     passes focus-stealing prevention at any level;
 *   - then, always, SDL_RaiseWindow, which asks for a token of its own.
 *     On Plasma 6.7 with the default focus-stealing prevention (Low) that
 *     alone raises the window, minimised or behind another; a bogus token
 *     on its own only marked it as wanting attention (ticket 11 Comments).
 */
#ifndef BS_UI_RAISE_H
#define BS_UI_RAISE_H

#include <SDL3/SDL.h>

#include "platform/raise_listener.h"

/* Takes a pending raise request, if any, and acts on it. */
void bs_ui_raise_take(SDL_Window *window, bs_raise_listener *listener);

#endif
