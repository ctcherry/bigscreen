/* The Display Mode Switcher's Win32 side; see display_win32.h. */
#include "display/display_win32.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <windows.h>

#include "display/mode_rules.h"
#include "osfile/mono.h"

/* What the CCD API says about one active path. */
typedef struct ccd_path {
    wchar_t device[CCHDEVICENAME]; /* the source's GDI name, \\.\DISPLAYn */
    char friendly[64];             /* the monitor's friendly name */
    int32_t refresh_mhz;           /* the exact rate the Display gets */
} ccd_path;

static void to_utf8(char *out, size_t size, const wchar_t *text)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, text, -1, out, (int)size, NULL, NULL))
        out[0] = '\0';
}

/* The active paths, read-only (QDC_ONLY_ACTIVE_PATHS). malloc'd; NULL with
 * *count 0 when there are none or Windows won't say. */
static ccd_path *read_ccd_paths(size_t *count)
{
    *count = 0;
    DISPLAYCONFIG_PATH_INFO *paths = NULL;
    DISPLAYCONFIG_MODE_INFO *modes = NULL;
    UINT32 path_count = 0, mode_count = 0;
    LONG rc;
    do {
        free(paths);
        free(modes);
        paths = NULL;
        modes = NULL;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS ||
            !path_count)
            return NULL;
        paths = calloc(path_count, sizeof *paths);
        modes = calloc(mode_count ? mode_count : 1, sizeof *modes);
        if (!paths || !modes)
            abort();
        rc = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths, &mode_count, modes, NULL);
    } while (rc == ERROR_INSUFFICIENT_BUFFER);
    ccd_path *out = NULL;
    if (rc == ERROR_SUCCESS && path_count) {
        out = calloc(path_count, sizeof *out);
        if (!out)
            abort();
        for (UINT32 i = 0; i < path_count; i++) {
            const DISPLAYCONFIG_PATH_INFO *p = &paths[i];
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {
                .header = {.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                           .size = sizeof source,
                           .adapterId = p->sourceInfo.adapterId,
                           .id = p->sourceInfo.id}};
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS)
                continue;
            ccd_path *c = &out[(*count)++];
            wcsncpy(c->device, source.viewGdiDeviceName, CCHDEVICENAME - 1);
            DISPLAYCONFIG_TARGET_DEVICE_NAME target = {
                .header = {.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,
                           .size = sizeof target,
                           .adapterId = p->targetInfo.adapterId,
                           .id = p->targetInfo.id}};
            if (DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS)
                to_utf8(c->friendly, sizeof c->friendly, target.monitorFriendlyDeviceName);
            /* The signal's own rate, else the path's. */
            UINT32 m = p->targetInfo.modeInfoIdx;
            if (m != DISPLAYCONFIG_PATH_MODE_IDX_INVALID && m < mode_count &&
                modes[m].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) {
                const DISPLAYCONFIG_RATIONAL *v = &modes[m].targetMode.targetVideoSignalInfo.vSyncFreq;
                c->refresh_mhz = bs_display_rational_mhz(v->Numerator, v->Denominator);
            }
            if (c->refresh_mhz <= 0)
                c->refresh_mhz =
                    bs_display_rational_mhz(p->targetInfo.refreshRate.Numerator, p->targetInfo.refreshRate.Denominator);
        }
    }
    free(paths);
    free(modes);
    if (!*count) {
        free(out);
        out = NULL;
    }
    return out;
}

static const ccd_path *find_ccd_path(const ccd_path *paths, size_t count, const wchar_t *device)
{
    for (size_t i = 0; i < count; i++)
        if (_wcsicmp(paths[i].device, device) == 0)
            return &paths[i];
    return NULL;
}

/* The device's modes at whole Hz, as exact rates, in the order Windows
 * lists them, with the index EnumDisplaySettingsExW knows each by.
 * Interlaced modes and other colour depths than the current one are left
 * out. Returns how many. */
static size_t read_legacy_modes(const wchar_t *device, DWORD bits, bs_display_os_mode *modes, DWORD *indices,
                                size_t cap)
{
    size_t n = 0;
    DEVMODEW dm = {.dmSize = sizeof dm};
    for (DWORD k = 0; n < cap && EnumDisplaySettingsExW(device, k, &dm, 0); k++) {
        if ((dm.dmFields & DM_DISPLAYFLAGS) && (dm.dmDisplayFlags & DM_INTERLACED))
            continue;
        if (bits && dm.dmBitsPerPel != bits)
            continue;
        bs_display_os_mode m = {.width = (int32_t)dm.dmPelsWidth,
                                .height = (int32_t)dm.dmPelsHeight,
                                .refresh_mhz = bs_display_legacy_mhz(dm.dmDisplayFrequency)};
        if (m.width <= 0 || m.height <= 0 || m.refresh_mhz <= 0)
            continue;
        modes[n] = m;
        indices[n] = k;
        n++;
        dm = (DEVMODEW){.dmSize = sizeof dm};
    }
    return n;
}

static void list_read(bs_display_win32_list *out, bool modes)
{
    *out = (bs_display_win32_list){0};
    size_t path_count;
    ccd_path *paths = read_ccd_paths(&path_count);
    bs_display_os_mode *legacy = modes ? malloc(BS_DISPLAY_WIN32_MODES_MAX * 4 * sizeof *legacy) : NULL;
    DWORD *indices = modes ? malloc(BS_DISPLAY_WIN32_MODES_MAX * 4 * sizeof *indices) : NULL;
    if (modes && (!legacy || !indices))
        abort();
    DISPLAY_DEVICEW dd = {.cb = sizeof dd};
    for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &dd, 0); i++, dd = (DISPLAY_DEVICEW){.cb = sizeof dd}) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
            continue;
        DEVMODEW cur = {.dmSize = sizeof cur};
        if (!EnumDisplaySettingsExW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &cur, 0))
            continue;
        char device[32];
        to_utf8(device, sizeof device, dd.DeviceName);
        const ccd_path *ccd = find_ccd_path(paths, path_count, dd.DeviceName);
        if (bs_display_device_is_virtual(device, dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER, ccd != NULL,
                                         cur.dmDisplayFrequency))
            continue;

        bs_display_win32 *items = realloc(out->items, (out->count + 1) * sizeof *items);
        if (!items)
            abort();
        out->items = items;
        bs_display_win32 *d = &out->items[out->count++];
        *d = (bs_display_win32){.primary = (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0, .current_index = -1};
        snprintf(d->device, sizeof d->device, "%s", device);
        to_utf8(d->adapter, sizeof d->adapter, dd.DeviceString);
        bs_display_device_name(d->name, sizeof d->name, ccd->friendly, device);

        size_t n = modes ? read_legacy_modes(dd.DeviceName, cur.dmBitsPerPel, legacy, indices,
                                             BS_DISPLAY_WIN32_MODES_MAX * 4)
                         : 0;
        for (size_t k = 0; k < n; k++)
            bs_display_modes_add(d->modes, &d->mode_count, BS_DISPLAY_WIN32_MODES_MAX, &legacy[k]);
        bs_display_modes_sort(d->modes, d->mode_count);
        /* Each mode's index for EnumDisplaySettingsExW: the first one
         * Windows lists at that size and rate, as a pick over its own list
         * would find (DC-14: set_mode reads no list again). */
        for (size_t m = 0; m < d->mode_count; m++)
            for (size_t k = 0; k < n; k++)
                if (legacy[k].width == d->modes[m].width && legacy[k].height == d->modes[m].height &&
                    legacy[k].refresh_mhz == d->modes[m].refresh_mhz) {
                    d->mode_enum[m] = indices[k];
                    break;
                }

        bs_display_os_mode listed = {.width = (int32_t)cur.dmPelsWidth,
                                     .height = (int32_t)cur.dmPelsHeight,
                                     .refresh_mhz = bs_display_legacy_mhz(cur.dmDisplayFrequency)};
        for (size_t k = 0; k < d->mode_count; k++) {
            const bs_display_os_mode *m = &d->modes[k];
            if (m->width == listed.width && m->height == listed.height && m->refresh_mhz == listed.refresh_mhz)
                d->current_index = (int)k;
        }
        d->current = listed;
        if (ccd->refresh_mhz > 0)
            d->current.refresh_mhz = ccd->refresh_mhz; /* exact: 23.976, not 23 */
    }
    free(indices);
    free(legacy);
    free(paths);
}

void bs_display_win32_list_read(bs_display_win32_list *out) { list_read(out, true); }
void bs_display_win32_list_read_names(bs_display_win32_list *out) { list_read(out, false); }

void bs_display_win32_list_free(bs_display_win32_list *list)
{
    free(list->items);
    *list = (bs_display_win32_list){0};
}

/* ---- Which Display -------------------------------------------------------- */

static _Atomic(void *) followed_monitor;

void bs_display_win32_follow_monitor(void *hmonitor) { atomic_store(&followed_monitor, hmonitor); }

static bool monitor_device(void *hmonitor, char *out, size_t size)
{
    MONITORINFOEXW mi = {.cbSize = sizeof mi};
    if (!hmonitor || !GetMonitorInfoW((HMONITOR)hmonitor, (MONITORINFO *)&mi))
        return false;
    to_utf8(out, size, mi.szDevice);
    return out[0] != '\0';
}

static const bs_display_win32 *find_device(const bs_display_win32_list *list, const char *device)
{
    for (size_t i = 0; i < list->count; i++)
        if (bs_display_device_matches(device, "", list->items[i].device))
            return &list->items[i];
    return NULL;
}

const bs_display_win32 *bs_display_win32_find(const bs_display_win32_list *list, const char *name)
{
    if (name && name[0]) {
        /* The device first: it is unique, and a friendly name another
         * Display has must not shadow it. */
        const bs_display_win32 *d = find_device(list, name);
        for (size_t i = 0; !d && i < list->count; i++)
            if (bs_display_device_matches(name, list->items[i].name, ""))
                d = &list->items[i];
        return d;
    }
    char device[32];
    const bs_display_win32 *d = NULL;
    if (monitor_device(atomic_load(&followed_monitor), device, sizeof device))
        d = find_device(list, device);
    for (size_t i = 0; !d && i < list->count; i++)
        if (list->items[i].primary)
            d = &list->items[i];
    return d ? d : list->count ? &list->items[0] : NULL;
}

bool bs_display_win32_monitor_name(void *hmonitor, char *out, size_t size)
{
    char device[32];
    if (!monitor_device(hmonitor, device, sizeof device))
        return false;
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list);
    const bs_display_win32 *d = find_device(&list, device);
    if (d)
        snprintf(out, size, "%s", d->name);
    bs_display_win32_list_free(&list);
    return d != NULL;
}

/* ---- Switch and restore ------------------------------------------------------ */

static const char *disp_change_reason(LONG rc)
{
    switch (rc) {
    case DISP_CHANGE_BADMODE:
        return "Windows says the mode isn't supported (DISP_CHANGE_BADMODE)";
    case DISP_CHANGE_FAILED:
        return "the display driver refused the mode (DISP_CHANGE_FAILED)";
    case DISP_CHANGE_RESTART:
        return "Windows wants a restart for this mode (DISP_CHANGE_RESTART)";
    case DISP_CHANGE_BADPARAM:
    case DISP_CHANGE_BADFLAGS:
        return "Windows rejected the request (DISP_CHANGE_BADPARAM)";
    case DISP_CHANGE_NOTUPDATED:
        return "Windows couldn't write the settings (DISP_CHANGE_NOTUPDATED)";
    case DISP_CHANGE_BADDUALVIEW:
        return "the Display is part of a DualView (DISP_CHANGE_BADDUALVIEW)";
    default:
        return "ChangeDisplaySettingsExW failed (a remote session can't change modes)";
    }
}

static const char *disp_change_code(LONG rc)
{
    switch (rc) {
    case DISP_CHANGE_BADMODE:
        return "DISP_CHANGE_BADMODE";
    case DISP_CHANGE_FAILED:
        return "DISP_CHANGE_FAILED";
    case DISP_CHANGE_RESTART:
        return "DISP_CHANGE_RESTART";
    case DISP_CHANGE_BADPARAM:
        return "DISP_CHANGE_BADPARAM";
    case DISP_CHANGE_BADFLAGS:
        return "DISP_CHANGE_BADFLAGS";
    case DISP_CHANGE_NOTUPDATED:
        return "DISP_CHANGE_NOTUPDATED";
    case DISP_CHANGE_BADDUALVIEW:
        return "DISP_CHANGE_BADDUALVIEW";
    default:
        return "ChangeDisplaySettingsExW failed";
    }
}

/* The desktop taking input now ("Default", "Winlogon", "Screen-saver");
 * false when it can't be opened, as for a secure desktop. */
static bool input_desktop(char *out, size_t size)
{
    HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desk)
        return false;
    wchar_t name[64];
    DWORD need = 0;
    bool ok = GetUserObjectInformationW(desk, UOI_NAME, name, sizeof name, &need);
    CloseDesktop(desk);
    if (ok)
        to_utf8(out, size, name);
    return ok && out[0];
}

/* A failed ChangeDisplaySettingsExW: the screensaver or a secure desktop
 * in front makes every change fail (winbox's Mystify did), so that is
 * named first (mode_rules.h); otherwise Windows' own reason. */
static void failure_reason(LONG rc, char *reason, size_t reason_size)
{
    BOOL saver = FALSE;
    if (!SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING, 0, &saver, 0))
        saver = FALSE;
    char desktop[64];
    bool named = input_desktop(desktop, sizeof desktop);
    if (!bs_display_blocked_reason(reason, reason_size, saver != FALSE, named ? desktop : NULL,
                                   disp_change_code(rc)))
        snprintf(reason, reason_size, "%s", disp_change_reason(rc));
}

/* ChangeDisplaySettingsExW blocks the loop until the driver has set the
 * mode (about 1 s through winbox's AVR): its time goes in the answer's
 * reason, for the log. */
static LONG change_settings(const wchar_t *device, DEVMODEW *dm, DWORD flags, double *ms)
{
    int64_t t0 = bs_mono_ns();
    LONG rc = ChangeDisplaySettingsExW(device, dm, NULL, flags, NULL);
    *ms = (double)(bs_mono_ns() - t0) / 1e6;
    return rc;
}

static void add_time(char *reason, size_t size, double ms)
{
    size_t len = strlen(reason);
    if (len < size)
        snprintf(reason + len, size - len, "%sin %.0f ms", len ? ", " : "", ms);
}

static void to_wide(wchar_t *out, size_t size, const char *text)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, out, (int)size))
        out[0] = L'\0';
}

/* After an answer that applied: the mode the Display is at now, at the
 * exact rate, for the log. */
static void describe_now(const char *device, char *reason, size_t size)
{
    bs_display_win32_list list;
    bs_display_win32_list_read_names(&list);
    const bs_display_win32 *now = find_device(&list, device);
    if (now)
        snprintf(reason, size, "now %dx%d@%.3f Hz", (int)now->current.width, (int)now->current.height,
                 now->current.refresh_mhz / 1000.0);
    else
        reason[0] = '\0';
    bs_display_win32_list_free(&list);
}

bool bs_display_win32_set_mode(const bs_display_win32 *d, int pick, char *reason, size_t reason_size)
{
    wchar_t device[CCHDEVICENAME];
    to_wide(device, CCHDEVICENAME, d->device);
    DEVMODEW cur = {.dmSize = sizeof cur};
    if (!EnumDisplaySettingsExW(device, ENUM_CURRENT_SETTINGS, &cur, 0)) {
        snprintf(reason, reason_size, "%s isn't attached any more", d->device);
        return false;
    }
    /* The mode by its index, checked against the list it was picked from:
     * Windows numbers them afresh when the Display changes. */
    DEVMODEW dm = {.dmSize = sizeof dm};
    bool found = pick >= 0 && (size_t)pick < d->mode_count &&
                 EnumDisplaySettingsExW(device, d->mode_enum[pick], &dm, 0) &&
                 (int32_t)dm.dmPelsWidth == d->modes[pick].width && (int32_t)dm.dmPelsHeight == d->modes[pick].height &&
                 bs_display_legacy_mhz(dm.dmDisplayFrequency) == d->modes[pick].refresh_mhz &&
                 dm.dmBitsPerPel == cur.dmBitsPerPel;
    if (!found) {
        snprintf(reason, reason_size, "%s no longer lists the mode picked for it", d->name);
        return false;
    }
    /* dm is the enumerated mode, progressive (read_legacy_modes lists no
     * interlaced one): ask for exactly it, scan type included (DC-9). */
    dm.dmDisplayFlags &= ~(DWORD)DM_INTERLACED;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL | DM_DISPLAYFLAGS;
    double ms;
    LONG rc = change_settings(device, &dm, CDS_FULLSCREEN, &ms);
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        failure_reason(rc, reason, reason_size);
        add_time(reason, reason_size, ms);
        return false;
    }
    describe_now(d->device, reason, reason_size);
    add_time(reason, reason_size, ms);
    return true;
}

bool bs_display_win32_restore(const bs_display_win32 *d, char *reason, size_t reason_size)
{
    wchar_t device[CCHDEVICENAME];
    to_wide(device, CCHDEVICENAME, d->device);
    double ms;
    LONG rc = change_settings(device, NULL, 0, &ms);
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        failure_reason(rc, reason, reason_size);
        add_time(reason, reason_size, ms);
        return false;
    }
    describe_now(d->device, reason, reason_size);
    add_time(reason, reason_size, ms);
    return true;
}
