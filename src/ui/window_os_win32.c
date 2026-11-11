/* The window's OS state on Windows; see window_os.h.
 *
 * Minimised: IsIconic, read whenever the loop asks, because Windows paints
 * a minimised fullscreen window (SDL's EXPOSED after MINIMIZED). Logged on
 * each change, like the display going off and on.
 *
 * Display off: RegisterPowerSettingNotification(GUID_CONSOLE_DISPLAY_STATE)
 * on the window, taken by a subclass (SetWindowSubclass; the raise
 * listener's is separate, instance_os_win32.c). Windows answers the
 * registration at once with the current state, then sends each change as
 * WM_POWERBROADCAST, on the loop thread while it pumps SDL's messages; the
 * subclass then wakes the loop so it stops or starts drawing. The display
 * going off by SC_MONITORPOWER, the power plan's timeout or the session
 * locking all count; a TV turned off by its own remote doesn't, unless
 * the Display then drops (ticket 18).
 *
 * Icons: SDL_RegisterApp sets only the class's icons, so WM_GETICON on the
 * window answered 0 for ICON_BIG, ICON_SMALL and ICON_SMALL2 (winbox).
 * The window gets its own from the exe's icon resource (bigscreen.rc's
 * icon 1), each at the system's size, loaded once for the process. */
#include "ui/window_os.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <commctrl.h>

#include "core/log.h"
#include "core/util.h"
#include "ui/ui.h"
#include "ui/visibility.h"

#define SUBCLASS_ID 0x6273766973 /* "bsvis" */

/* GUID_CONSOLE_DISPLAY_STATE, spelled out so no import library has to
 * define it. */
static const GUID console_display_state = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

struct bs_window_os {
    HWND hwnd;
    HPOWERNOTIFY power;
    bool subclassed;
    bool display_off;
    bool minimized; /* as last read, for the log */
};

static LRESULT CALLBACK subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
    bs_window_os *w = (bs_window_os *)data;
    if (msg == WM_POWERBROADCAST && wp == PBT_POWERSETTINGCHANGE && lp) {
        const POWERBROADCAST_SETTING *s = (const POWERBROADCAST_SETTING *)lp;
        if (IsEqualGUID(&s->PowerSetting, &console_display_state) && s->DataLength >= sizeof(DWORD)) {
            DWORD state;
            memcpy(&state, s->Data, sizeof state);
            bool off = bs_visibility_display_state_off((uint32_t)state);
            BS_LOG_D("ui", "console display state %lu", (unsigned long)state);
            if (off != w->display_off) {
                w->display_off = off;
                BS_LOG_I("ui", "the display is %s at %.0f ms", off ? "off: not drawing" : "on again: drawing",
                         (double)SDL_GetTicks());
                bs_ui_wake(); /* the loop re-reads it */
            }
        }
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, subclass_proc, id);
        w->subclassed = false;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static HWND hwnd_of(SDL_Window *window)
{
    return window ? SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL)
                  : NULL;
}

/* The exe's icon at the system metric's size; NULL without one. Kept for
 * the process (both windows share them; never destroyed). */
static HICON exe_icon(int metric_x, int metric_y)
{
    return LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(metric_x),
                      GetSystemMetrics(metric_y), LR_DEFAULTCOLOR);
}

/* An icon's width in pixels, 0 for none. */
static int icon_width(HICON icon)
{
    ICONINFO info;
    if (!icon || !GetIconInfo(icon, &info))
        return 0;
    BITMAP bm = {0};
    GetObjectW(info.hbmColor ? info.hbmColor : info.hbmMask, sizeof bm, &bm);
    if (info.hbmColor)
        DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    return (int)bm.bmWidth;
}

void bs_window_os_set_icons(SDL_Window *window)
{
    static HICON big, small;
    HWND hwnd = hwnd_of(window);
    if (!hwnd)
        return;
    if (!big)
        big = exe_icon(SM_CXICON, SM_CYICON);
    if (!small)
        small = exe_icon(SM_CXSMICON, SM_CYSMICON);
    if (!big || !small) {
        BS_LOG_W("ui", "can't load the exe's icon (error %lu): the window keeps its class icon",
                 (unsigned long)GetLastError());
        return;
    }
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
    /* What the taskbar and Alt+Tab will be told. */
    BS_LOG_I("ui", "window icons: WM_GETICON gives %d px big, %d px small, %d px small2",
             icon_width((HICON)SendMessageW(hwnd, WM_GETICON, ICON_BIG, 0)),
             icon_width((HICON)SendMessageW(hwnd, WM_GETICON, ICON_SMALL, 0)),
             icon_width((HICON)SendMessageW(hwnd, WM_GETICON, ICON_SMALL2, 0)));
}

bs_window_os *bs_window_os_attach(SDL_Window *window)
{
    HWND hwnd = hwnd_of(window);
    if (!hwnd)
        return NULL;
    bs_window_os *w = bs_xcalloc(1, sizeof *w);
    w->hwnd = hwnd;
    w->subclassed = SetWindowSubclass(hwnd, subclass_proc, SUBCLASS_ID, (DWORD_PTR)w);
    if (w->subclassed)
        w->power = RegisterPowerSettingNotification(hwnd, &console_display_state, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!w->power)
        BS_LOG_W("ui", "can't follow the display's power (error %lu): frames may be drawn while it is off",
                 (unsigned long)GetLastError());
    return w;
}

void bs_window_os_detach(bs_window_os *w)
{
    if (!w)
        return;
    if (w->power)
        UnregisterPowerSettingNotification(w->power);
    if (w->subclassed)
        RemoveWindowSubclass(w->hwnd, subclass_proc, SUBCLASS_ID);
    free(w);
}

bool bs_window_os_minimized(bs_window_os *w)
{
    if (!w)
        return false;
    bool minimized = IsIconic(w->hwnd);
    if (minimized != w->minimized) {
        w->minimized = minimized;
        BS_LOG_I("ui", "the window is %s at %.0f ms", minimized ? "minimised: not drawing" : "shown again: drawing",
                 (double)SDL_GetTicks());
    }
    return minimized;
}
bool bs_window_os_display_off(const bs_window_os *w) { return w && w->display_off; }
