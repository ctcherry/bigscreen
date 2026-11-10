/* Which Display the window is on, on Windows; see display_target.h. SDL
 * names the window's Display; its HMONITOR goes to the Win32 backend,
 * which makes it the default Display, and the adapter is told so it can
 * adopt it (it logs whether it does). */
#include "ui/display_target.h"

#include "core/log.h"
#include "display/display_win32.h"
#include "platform/display_port.h"

void bs_ui_display_target(SDL_Window *window, struct bs_display_adapter *display)
{
    SDL_DisplayID id = window ? SDL_GetDisplayForWindow(window) : 0;
    void *hmonitor = id ? SDL_GetPointerProperty(SDL_GetDisplayProperties(id),
                                                 SDL_PROP_DISPLAY_WINDOWS_HMONITOR_POINTER, NULL)
                        : NULL;
    char name[BS_DISPLAY_NAME_MAX];
    if (!hmonitor)
        BS_LOG_W("ui", "can't tell which Display the window is on (%s): the default is the primary",
                 id ? "no HMONITOR" : SDL_GetError());
    else if (bs_display_win32_monitor_name(hmonitor, name, sizeof name))
        BS_LOG_I("ui", "the window is on %s", name);
    else
        BS_LOG_I("ui", "the window is on a Display bigscreen doesn't list: the default is the primary");
    bs_display_win32_follow_monitor(hmonitor);
    /* The adapter names its Display once found (ticket 17): it moves to
     * this one only while nothing is switched. */
    bs_display_adapter_follow_default(display);
}
