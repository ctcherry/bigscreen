/* Raising the window; see raise.h. */
#include "ui/raise.h"

#include "core/log.h"
#include "ui/raise_os.h"

void bs_ui_raise_attach(SDL_Window *window) { bs_ui_raise_os_attach(window); }

void bs_ui_raise_detach(void) { bs_ui_raise_os_attach(NULL); }

void bs_ui_raise_take(SDL_Window *window)
{
    char token[BS_INSTANCE_TOKEN_MAX];
    if (!window || !bs_instance_take(token))
        return;
    if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
        SDL_RestoreWindow(window);
    /* Both, when there's a token: a stale or foreign token only makes KWin
     * mark the window as wanting attention, and then SDL's own request
     * (which KWin's default focus-stealing prevention lets through) still
     * raises it. A valid token makes the second request a no-op. */
    const char *how = bs_ui_raise_os_activate(window, token);
    BS_LOG_I("ui", "a second launch: raising the window (%s)", how);
    SDL_RaiseWindow(window);
}
