/*
 * A Display's mode as both backends have it, the length of a Display's
 * name, and the one rule for picking a mode for a rate (DC-13): the
 * Wayland library (display.c), the Win32 backend (display_win32.c,
 * display_os_win32.c) and `display-modes` all pick with
 * bs_display_modes_pick.
 *
 * Plain C, like the rest of src/display/.
 */
#ifndef BS_DISPLAY_MODE_PICK_H
#define BS_DISPLAY_MODE_PICK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The longest Display name kept, with its NUL: a Wayland output's
 * connector ("HDMI-A-2") or a Windows CCD friendly name ("KYREL-AVR"). */
#define BS_DISPLAY_NAME_MAX 64

/* A mode as the OS has it. Refresh rates are integers in mHz
 * (23976 = 23.976 Hz); 0 = not a fixed rate. `preferred` is the
 * compositor's preferred mode on Wayland; Windows marks none.
 * `interlaced` comes from KDE device v24+ (the cvt event's flags); it is
 * false where the compositor doesn't say, and Windows lists no interlaced
 * mode (DC-9). */
typedef struct bs_display_os_mode {
    int32_t width;
    int32_t height;
    int32_t refresh_mhz;
    bool preferred;
    bool interlaced;
    /* HDR output (ADR 0014, ticket 03): the output's HDR and wide colour
     * gamut, BS_DISPLAY_FLAG_*. A Display's current mode carries its
     * state where the OS says (KDE); in a request KEEP leaves it as it is.
     * The listed modes and the pick ignore them. */
    uint8_t hdr;
    uint8_t wcg;
} bs_display_os_mode;

enum {
    BS_DISPLAY_FLAG_KEEP = 0, /* in a request: leave it; in a state: not known */
    BS_DISPLAY_FLAG_OFF = 1,
    BS_DISPLAY_FLAG_ON = 2,
};

/* The index of the mode of `want`'s size whose rate is nearest want's,
 * within 0.5% of it; on a tie the preferred one, else the first. -1 when
 * none is (a mode with no fixed rate never is). A progressive mode wins
 * over an interlaced one whatever their distance, so an interlaced mode is
 * picked only when no progressive mode of that size is within 0.5%. */
int bs_display_modes_pick(const bs_display_os_mode *modes, size_t count, const bs_display_os_mode *want);

#endif
