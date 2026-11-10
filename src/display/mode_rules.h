/*
 * The Win32 Display backend's pure rules (display_win32.c), kept apart
 * from the Win32 calls so tests run them on every OS:
 *
 *   - exact rates: the legacy API (EnumDisplaySettingsExW) gives whole Hz
 *     and lists a TV's 1000/1001 rates as N-1 (23, 29, 59), as Kodi, SDL3
 *     and Jellyfin Media Player read them; QueryDisplayConfig gives the
 *     current mode's exact rate as a fraction;
 *   - a Display's mode list (sizes and rates, without duplicates) and
 *     picking a mode for a rate, with the same 0.5% rule as Wayland's;
 *   - which devices are skipped (mirror and virtual ones) and how a
 *     Display is named and matched;
 *   - why a switch failed when the screensaver or a secure desktop was in
 *     front (Windows changes no modes then), rather than blaming the
 *     driver.
 *
 * Plain C, like the rest of src/display/.
 */
#ifndef BS_DISPLAY_MODE_RULES_H
#define BS_DISPLAY_MODE_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display/display_os.h"

/* A whole-Hz legacy rate in mHz: N-1 where N is a multiple of 24 or 30 is
 * N/1.001 (23 -> 23976, 29 -> 29970, 59 -> 59940, 119 -> 119880); any
 * other N is N.000. 0 for 0 and 1, which mean "the hardware's default". */
int32_t bs_display_legacy_mhz(uint32_t hz);
/* A rational rate (DISPLAYCONFIG_RATIONAL) in mHz, rounded; 0 when the
 * denominator is 0. */
int32_t bs_display_rational_mhz(uint32_t numerator, uint32_t denominator);

/* Adds a mode to a list of `*count` (room for `cap`) unless it is already
 * there. false when it wasn't added (a duplicate, no room, or no rate). */
bool bs_display_modes_add(bs_display_os_mode *modes, size_t *count, size_t cap, const bs_display_os_mode *m);
/* Largest size first, then the lowest rate first. */
void bs_display_modes_sort(bs_display_os_mode *modes, size_t count);
/* The index of the mode of `want`'s size whose rate is nearest, within
 * 0.5% of it (the first one on a tie); -1 when none is. */
int bs_display_modes_pick(const bs_display_os_mode *modes, size_t count, const bs_display_os_mode *want);

/* Whether a device is a mirror or virtual one, never a Display bigscreen
 * lists or switches: a mirroring driver, a `DISPLAYV` device (the
 * accessibility mirror on winbox, \\.\DISPLAYV1), no active CCD path,
 * or no fixed current rate (0 or 1 Hz). */
bool bs_display_device_is_virtual(const char *device, bool mirroring, bool has_path, uint32_t current_hz);

/* A Display's name: its CCD friendly name ("KYREL-AVR"), else its device
 * ("\\.\DISPLAY1"). */
void bs_display_device_name(char *out, size_t size, const char *friendly, const char *device);
/* Whether `wanted` names this Display: its name, or its device, ignoring
 * ASCII case. */
bool bs_display_device_matches(const char *wanted, const char *name, const char *device);

/* A refused mode change, when something is in front of the desktop: the
 * screensaver (`screensaver` from SPI_GETSCREENSAVERRUNNING, or an input
 * desktop called "Screen-saver"), a secure desktop (the input desktop
 * "Winlogon", or `input_desktop` NULL: it couldn't be opened, as for the
 * lock screen, sign-in, Ctrl+Alt+Del and UAC prompts), or another desktop.
 * Writes the reason, ending in ChangeDisplaySettingsExW's `code`
 * ("DISP_CHANGE_FAILED"), and returns true; false (out untouched) when the
 * input desktop is "Default" and no screensaver runs, so the driver's
 * reason stands. */
bool bs_display_blocked_reason(char *out, size_t size, bool screensaver, const char *input_desktop,
                               const char *code);

#endif
