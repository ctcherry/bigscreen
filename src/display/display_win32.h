/*
 * The Display Mode Switcher's Win32 side (spec module 13, ADR 0011): the
 * Displays and their modes, a switch and the desktop mode put back. The
 * Windows counterpart of display.h, with no core headers, under the
 * Display backend (display_os_win32.c) and `display-modes`.
 *
 *   - A Display is a device attached to the desktop (\\.\DISPLAYn), its
 *     id for the backend (display_os.h), named for people by its monitor's
 *     CCD friendly name ("KYREL-AVR", the string SDL_GetDisplayName
 *     returns), which two TVs of one model share (Codex PX-3). Mirror and
 *     virtual devices are left out (mode_rules.h).
 *   - Modes come from EnumDisplaySettingsExW at whole Hz, read as exact
 *     rates (mode_rules.h); the current mode's rate is the exact one
 *     QueryDisplayConfig reports. The CCD API is only read, never used to
 *     switch: a SetDisplayConfig change isn't undone when the process ends.
 *   - Switch: ChangeDisplaySettingsExW(dev, &devmode, NULL, CDS_FULLSCREEN,
 *     NULL), which Windows undoes itself when the process ends, crash
 *     included (ADR 0011). Restore: ChangeDisplaySettingsExW(dev, NULL,
 *     NULL, 0, NULL), back to the registry (desktop) mode. Both are
 *     synchronous.
 *
 * Windows-only; plain C over user32.
 */
#ifndef BS_DISPLAY_WIN32_H
#define BS_DISPLAY_WIN32_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display/display_os.h"

#define BS_DISPLAY_WIN32_MODES_MAX 256

/* One Display as it is now. */
typedef struct bs_display_win32 {
    char name[BS_DISPLAY_NAME_MAX]; /* the friendly name, else the device */
    char device[32];                /* "\\.\DISPLAY1" */
    char adapter[128];              /* the GPU, "NVIDIA GeForce GTX 9xx" */
    bool primary;
    bs_display_os_mode current;     /* at the exact (CCD) rate */
    bs_display_os_mode modes[BS_DISPLAY_WIN32_MODES_MAX]; /* largest first */
    uint32_t mode_enum[BS_DISPLAY_WIN32_MODES_MAX]; /* each one's EnumDisplaySettingsExW index */
    size_t mode_count;
    int current_index;              /* into modes, -1 when not listed */
} bs_display_win32;

typedef struct bs_display_win32_list {
    bs_display_win32 *items;
    size_t count;
} bs_display_win32_list;

/* Reads every Display now. An empty list when there are none. */
void bs_display_win32_list_read(bs_display_win32_list *out);
/* The same without the modes (mode_count 0, current_index -1): what the
 * Displays are called and their current mode. Listing the modes is one
 * EnumDisplaySettingsExW call per mode, the slow part with some drivers,
 * so only what switches or lists the modes reads them. */
void bs_display_win32_list_read_names(bs_display_win32_list *out);
void bs_display_win32_list_free(bs_display_win32_list *list);

/* The Display called `name` (its device, or its friendly name, ignoring
 * ASCII case; a friendly name several share names the first listed), or
 * with NULL or "" the default: the one the window is on (as last told with
 * bs_display_win32_follow_monitor), else the primary, else the first.
 * NULL when there is no such Display. */
const bs_display_win32 *bs_display_win32_find(const bs_display_win32_list *list, const char *name);

/* The monitor (HMONITOR, from SDL_PROP_DISPLAY_WINDOWS_HMONITOR_POINTER)
 * the window is on, for the default Display; NULL forgets it. Any thread. */
void bs_display_win32_follow_monitor(void *hmonitor);
/* The name of the Display behind a monitor, into `out`. false when it
 * isn't one bs_display_win32_list_read lists. */
bool bs_display_win32_monitor_name(void *hmonitor, char *out, size_t size);

/* Sets `d`'s mode to d->modes[pick] (from a list read with its modes,
 * picked with bs_display_modes_pick), with CDS_FULLSCREEN. true when
 * Windows applied it; else false with the reason in `reason`. Reads no
 * mode list of its own (DC-14). */
bool bs_display_win32_set_mode(const bs_display_win32 *d, int pick, char *reason, size_t reason_size);
/* Puts `d` back to its registry (desktop) mode. As set_mode. */
bool bs_display_win32_restore(const bs_display_win32 *d, char *reason, size_t reason_size);

#endif
