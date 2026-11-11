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
 *                      It also gives the window its own icons, reads
 *                      its real styles and rect (is it still fullscreen,
 *                      on top?) and steps it back when it loses the
 *                      focus (Windows ticket 34).
 */
#ifndef BS_UI_WINDOW_OS_H
#define BS_UI_WINDOW_OS_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct bs_window_os bs_window_os;

/* Gives a just-opened window its own big and small icons, the exe's icon
 * at the system's sizes (WM_SETICON), so WM_GETICON answers for the
 * taskbar and Alt+Tab, not only the class icons. Nothing on Linux (the
 * desktop file names the icon). */
void bs_window_os_set_icons(SDL_Window *window);

/* Once the window is open; NULL when there is nothing to watch. Detach
 * before the window is destroyed. */
bs_window_os *bs_window_os_attach(SDL_Window *window);
void bs_window_os_detach(bs_window_os *w);
/* The OS says the window is minimised, whatever SDL's last event was.
 * Windows logs each change. */
bool bs_window_os_minimized(bs_window_os *w);
/* The console's display is off (not merely dimmed). */
bool bs_window_os_display_off(const bs_window_os *w);

/* Whether the OS shows the window fullscreen (Windows ticket 34): on
 * Windows no caption or sizing frame, its whole monitor covered, not
 * minimised, and on top when `topmost`; else false with what is wrong in
 * `why`. On Linux true: SDL's flag is all there is to read. */
bool bs_window_os_fullscreen_intact(SDL_Window *window, bool topmost, char *why, size_t size);
/* The window lost the focus while on top: Windows takes it off the top
 * and puts it just below the window that has the focus (HWND_NOTOPMOST
 * alone would lift it above that one). Call before
 * SDL_SetWindowAlwaysOnTop(false). Nothing on Linux. */
void bs_window_os_step_back(SDL_Window *window);
/* The window's styles for the log ("popup, no caption, topmost"), "" on
 * Linux. */
void bs_window_os_describe(SDL_Window *window, char *out, size_t size);

#endif
