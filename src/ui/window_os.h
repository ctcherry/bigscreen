/*
 * What the OS says about the window beyond SDL's window events, for the
 * loop's "can it be seen" (visibility.h; ADR 0012):
 *
 *   window_os_linux.c  nothing: SDL's events are the whole story, as
 *                      before (Wayland stalls are the pacer's).
 *   window_os_win32.c  IsIconic, and the console's display power: it
 *                      subclasses the window and registers for
 *                      GUID_CONSOLE_DISPLAY_STATE (the W14 fallback), and
 *                      wakes the loop when the display goes off or on.
 */
#ifndef BS_UI_WINDOW_OS_H
#define BS_UI_WINDOW_OS_H

#include <SDL3/SDL.h>
#include <stdbool.h>

typedef struct bs_window_os bs_window_os;

/* Once the window is open; NULL when there is nothing to watch. Detach
 * before the window is destroyed. */
bs_window_os *bs_window_os_attach(SDL_Window *window);
void bs_window_os_detach(bs_window_os *w);
/* The OS says the window is minimised, whatever SDL's last event was.
 * Windows logs each change. */
bool bs_window_os_minimized(bs_window_os *w);
/* The console's display is off (not merely dimmed). */
bool bs_window_os_display_off(const bs_window_os *w);

#endif
