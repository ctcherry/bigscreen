/*
 * The OS half of raising the window (raise.h; ADR 0012):
 * raise_linux.c (xdg-activation over SDL's Wayland connection) and
 * raise_win32.c (the window subclass that takes the raise message).
 */
#ifndef BS_UI_RAISE_OS_H
#define BS_UI_RAISE_OS_H

#include <SDL3/SDL.h>

/* Hand the open window to the raise listener, or take it back (NULL). */
void bs_ui_raise_os_attach(SDL_Window *window);
/* Activates the window with the second launch's token ("" when it brought
 * none), before SDL_RaiseWindow. Returns how, for the log line. */
const char *bs_ui_raise_os_activate(SDL_Window *window, const char *token);

#endif
