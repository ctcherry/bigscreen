/* Raising the window on Windows (raise_os.h; ADR 0011). A second launch
 * sends the registered raise message to our window, so the window is
 * handed to the single instance's listener, which subclasses it
 * (instance_win32.h). The second launch granted us the foreground with
 * AllowSetForegroundWindow, so there is no token and SDL_RaiseWindow's
 * SetForegroundWindow is enough. */
#include "ui/raise_os.h"

#include "platform/instance_win32.h"

void bs_ui_raise_os_attach(SDL_Window *window)
{
    void *hwnd = window ? SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                                 SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL)
                        : NULL;
    bs_instance_win32_set_window(hwnd);
}

const char *bs_ui_raise_os_activate(SDL_Window *window, const char *token)
{
    return "the second launch let it take the foreground";
}
