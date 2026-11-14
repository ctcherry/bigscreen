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
 * Pads arriving (review finding UL-1): the same subclass takes
 * WM_DEVICECHANGE, registered for HID device interfaces, and tells the pad
 * watcher (pad_watcher_win32.c), which wakes the loop to look for new
 * pads; SDL itself only notices them inside SDL_UpdateJoysticks. Only a
 * HID interface arriving or going counts (bs_pad_device_change_is_pad,
 * ticket 224): every top-level window also gets broadcasts (volumes,
 * ports, DBT_DEVNODES_CHANGED), and a TV and AVR cycling sent enough of
 * them, when every interface class was registered, to show "pads 17" in
 * the wakes line with no pad connected.
 *
 * Icons: SDL_RegisterApp sets only the class's icons, so WM_GETICON on the
 * window answered 0 for ICON_BIG, ICON_SMALL and ICON_SMALL2 (winbox).
 * The window gets its own from the exe's icon resource (bigscreen.rc's
 * icon 1), each at the system's size, loaded once for the process.
 *
 * Fullscreen (ticket 34): the window's own GWL_STYLE, GWL_EXSTYLE and
 * rect are read against its monitor's, so a caption or a frame that SDL's
 * flag doesn't show is still found and put back. Stepping back on losing
 * the focus puts the window just below the one that took it, which also
 * ends its topmost status (SetWindowPos: a topmost window placed after a
 * non-topmost one loses it), so Alt+Tab's choice shows at once. Window
 * ghosting is off for the process: Windows' "Not Responding" stand-in
 * has a caption and frame. */
#include "ui/window_os.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <commctrl.h>
#include <dbt.h>

#include "core/log.h"
#include "core/util.h"
#include "ui/mono.h" /* "at N ms": the loop's clock, as its display lines */
#include "ui/pad_watcher.h"
#include "ui/ui.h"
#include "ui/visibility.h"

#define SUBCLASS_ID 0x6273766973 /* "bsvis" */

/* GUID_CONSOLE_DISPLAY_STATE, spelled out so no import library has to
 * define it. */
static const GUID console_display_state = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

struct bs_window_os {
    HWND hwnd;
    HPOWERNOTIFY power;
    HDEVNOTIFY devices; /* WM_DEVICECHANGE for HID device interfaces */
    bool subclassed;
    bool display_off;
    bool minimized; /* as last read, for the log */
};

/* A WM_DEVICECHANGE: a hot-plug for the pad watcher only if it may be a
 * pad (pad_poll_rules.h); anything else is logged and wakes nothing. */
static void on_device_change(WPARAM wp, LPARAM lp)
{
    bs_device_change change = wp == DBT_DEVICEARRIVAL          ? BS_DEVICE_ARRIVED
                              : wp == DBT_DEVICEREMOVECOMPLETE ? BS_DEVICE_REMOVED
                              : wp == DBT_DEVNODES_CHANGED     ? BS_DEVICE_NODES_CHANGED
                                                               : BS_DEVICE_OTHER;
    const DEV_BROADCAST_HDR *hdr = (const DEV_BROADCAST_HDR *)lp;
    bool is_interface = (change == BS_DEVICE_ARRIVED || change == BS_DEVICE_REMOVED) && hdr &&
                     hdr->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE &&
                     hdr->dbch_size >= offsetof(DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name);
    bs_device_class cls = {0};
    if (is_interface) {
        const GUID *g = &((const DEV_BROADCAST_DEVICEINTERFACE_W *)lp)->dbcc_classguid;
        cls.d1 = (uint32_t)g->Data1;
        cls.d2 = g->Data2;
        cls.d3 = g->Data3;
        memcpy(cls.d4, g->Data4, sizeof cls.d4);
    }
    if (bs_pad_device_change_is_pad(change, is_interface, &cls)) {
        BS_LOG_D("ui", "device change 0x%04lx (HID): looking for pads", (unsigned long)wp);
        bs_pad_watcher_device_changed();
    } else if (is_interface) {
        BS_LOG_D("ui", "device change 0x%04lx (class {%08lX-%04X-%04X-...}): not a pad", (unsigned long)wp,
                 (unsigned long)cls.d1, cls.d2, cls.d3);
    } else {
        BS_LOG_D("ui", "device change 0x%04lx (type %ld): not a pad", (unsigned long)wp,
                 hdr && change != BS_DEVICE_NODES_CHANGED ? (long)hdr->dbch_devicetype : -1L);
    }
}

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
                         bs_mono_ms());
                bs_ui_wake(BS_WAKE_WINDOW); /* the loop re-reads it */
            }
        }
    }
    if (msg == WM_DEVICECHANGE &&
        (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE || wp == DBT_DEVNODES_CHANGED))
        on_device_change(wp, lp);
    if (msg == WM_NCDESTROY) {
        bs_pad_watcher_device_listener(false);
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
    /* No "Not Responding" ghost: a stall (a driver's swap through a TV
     * re-lock) would put a captioned copy of the window over the TV
     * (ticket 34). Task Manager still ends a hung bigscreen. */
    DisableProcessWindowsGhosting();
    bs_window_os *w = bs_xcalloc(1, sizeof *w);
    w->hwnd = hwnd;
    w->subclassed = SetWindowSubclass(hwnd, subclass_proc, SUBCLASS_ID, (DWORD_PTR)w);
    if (w->subclassed)
        w->power = RegisterPowerSettingNotification(hwnd, &console_display_state, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!w->power)
        BS_LOG_W("ui", "can't follow the display's power (error %lu): frames may be drawn while it is off",
                 (unsigned long)GetLastError());
    if (w->subclassed) {
        /* HID only, as SDL's own joystick thread: no other class can show
         * SDL a new pad (pad_poll_rules.h). */
        DEV_BROADCAST_DEVICEINTERFACE_W filter = {.dbcc_size = sizeof filter,
                                                  .dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE};
        filter.dbcc_classguid.Data1 = bs_device_class_hid.d1;
        filter.dbcc_classguid.Data2 = bs_device_class_hid.d2;
        filter.dbcc_classguid.Data3 = bs_device_class_hid.d3;
        memcpy(filter.dbcc_classguid.Data4, bs_device_class_hid.d4, sizeof filter.dbcc_classguid.Data4);
        w->devices = RegisterDeviceNotificationW(hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    }
    if (w->devices)
        bs_pad_watcher_device_listener(true);
    else
        BS_LOG_W("ui", "can't follow devices arriving (error %lu): looking for new pads every %d s instead",
                 (unsigned long)GetLastError(), BS_PAD_ENUM_POLL_MS / 1000);
    return w;
}

void bs_window_os_detach(bs_window_os *w)
{
    if (!w)
        return;
    bs_pad_watcher_device_listener(false);
    if (w->devices)
        UnregisterDeviceNotification(w->devices);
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
                 bs_mono_ms());
    }
    return minimized;
}
bool bs_window_os_display_off(const bs_window_os *w) { return w && w->display_off; }

void bs_window_os_describe(SDL_Window *window, char *out, size_t size)
{
    HWND hwnd = hwnd_of(window);
    if (!hwnd) {
        snprintf(out, size, "no window");
        return;
    }
    LONG style = GetWindowLongW(hwnd, GWL_STYLE), ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
    RECT r = {0};
    GetWindowRect(hwnd, &r);
    snprintf(out, size, "%s, %s%s, %s, %ldx%ld at %ld,%ld (style 0x%08lx, ex 0x%08lx)",
             (style & WS_POPUP) ? "popup" : "overlapped", (style & WS_CAPTION) == WS_CAPTION ? "caption" : "no caption",
             (style & WS_THICKFRAME) ? ", sizing frame" : "", (ex & WS_EX_TOPMOST) ? "topmost" : "not topmost",
             (long)(r.right - r.left), (long)(r.bottom - r.top), (long)r.left, (long)r.top, (unsigned long)style,
             (unsigned long)ex);
}

bool bs_window_os_fullscreen_intact(SDL_Window *window, bool topmost, char *why, size_t size)
{
    HWND hwnd = hwnd_of(window);
    if (!hwnd)
        return true;
    LONG style = GetWindowLongW(hwnd, GWL_STYLE), ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
    MONITORINFO mi = {.cbSize = sizeof mi};
    RECT r = {0};
    bool covers = GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) && GetWindowRect(hwnd, &r) &&
                  EqualRect(&r, &mi.rcMonitor);
    const char *wrong = NULL;
    if (IsIconic(hwnd))
        wrong = "minimised"; /* not ours to undo: the Household minimised it */
    else if (style & (WS_CAPTION | WS_THICKFRAME))
        wrong = (style & WS_CAPTION) ? "it has a caption" : "it has a sizing frame";
    else if (!covers)
        wrong = "it doesn't cover its monitor";
    else if (topmost && !(ex & WS_EX_TOPMOST))
        wrong = "it isn't on top";
    if (!wrong || IsIconic(hwnd))
        return true;
    char now[160];
    bs_window_os_describe(window, now, sizeof now);
    snprintf(why, size, "%s (%s; the monitor is %ldx%ld at %ld,%ld)", wrong, now,
             (long)(mi.rcMonitor.right - mi.rcMonitor.left), (long)(mi.rcMonitor.bottom - mi.rcMonitor.top),
             (long)mi.rcMonitor.left, (long)mi.rcMonitor.top);
    return false;
}

void bs_window_os_step_back(SDL_Window *window)
{
    HWND hwnd = hwnd_of(window);
    if (!hwnd || !(GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        return;
    HWND fg = GetForegroundWindow();
    /* Below a non-topmost foreground window (ending our topmost status in
     * the same move); with none, or a topmost one, behind every topmost. */
    HWND after = fg && fg != hwnd && !(GetWindowLongW(fg, GWL_EXSTYLE) & WS_EX_TOPMOST) ? fg : HWND_NOTOPMOST;
    SetWindowPos(hwnd, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
