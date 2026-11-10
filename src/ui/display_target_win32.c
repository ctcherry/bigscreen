/* Which Display the window is on, on Windows; see display_target.h. SDL
 * names the window's Display; its HMONITOR goes to the Win32 backend,
 * which resolves it to \\.\DISPLAYn at the next switch or restore. */
#include "ui/display_target.h"

#include "core/log.h"
#include "display/display_win32.h"

void bs_ui_display_target(SDL_Window *window)
{
    SDL_DisplayID id = window ? SDL_GetDisplayForWindow(window) : 0;
    void *hmonitor = id ? SDL_GetPointerProperty(SDL_GetDisplayProperties(id),
                                                 SDL_PROP_DISPLAY_WINDOWS_HMONITOR_POINTER, NULL)
                        : NULL;
    if (!hmonitor) {
        BS_LOG_W("ui", "can't tell which Display the window is on (%s); switching the primary",
                 id ? "no HMONITOR" : SDL_GetError());
        bs_display_win32_follow_monitor(NULL);
        return;
    }
    bs_display_win32_follow_monitor(hmonitor);
    char name[BS_DISPLAY_NAME_MAX];
    if (bs_display_win32_monitor_name(hmonitor, name, sizeof name))
        BS_LOG_I("ui", "the window is on %s: that is the Display switched", name);
    else
        BS_LOG_I("ui", "the window is on a Display bigscreen doesn't list: switching the primary");
}
