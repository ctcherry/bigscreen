/* The window's OS state on Linux; see window_os.h. Nothing beyond SDL's
 * events: the loop behaves as it did before window_os.h. */
#include "ui/window_os.h"

#include <stddef.h>

void bs_window_os_set_icons(SDL_Window *window) {}
bs_window_os *bs_window_os_attach(SDL_Window *window) { return NULL; }
void bs_window_os_detach(bs_window_os *w) {}
bool bs_window_os_minimized(bs_window_os *w) { return false; }
bool bs_window_os_display_off(const bs_window_os *w) { return false; }
bool bs_window_os_fullscreen_intact(SDL_Window *window, bool topmost, char *why, size_t size) { return true; }
void bs_window_os_step_back(SDL_Window *window) {}
void bs_window_os_describe(SDL_Window *window, char *out, size_t size)
{
    if (size)
        out[0] = '\0';
}
