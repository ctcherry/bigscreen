/*
 * Whether the window can be seen (ADR 0004: nothing is drawn while it
 * can't). Three inputs, any one of which hides it:
 *
 *   - SDL's window events, last one wins: HIDDEN, MINIMIZED and OCCLUDED
 *     hide; SHOWN, RESTORED, EXPOSED and MAXIMIZED show.
 *   - The OS saying the window is minimised, whatever event came last.
 *     Windows sends a WM_PAINT (SDL's EXPOSED) after a fullscreen window
 *     is minimised, so the events alone would draw it again (winbox,
 *     W13: a frame for every input while minimised).
 *   - The console's display being off (Windows: GUID_CONSOLE_DISPLAY_STATE;
 *     the hardware checklist's W14 fallback). Dimmed still counts as on.
 *
 * Pure, so tests/ui/ runs it on every OS. window_os.h reads the OS's two;
 * on Linux it reports neither, so only the events count, as before.
 */
#ifndef BS_UI_VISIBILITY_H
#define BS_UI_VISIBILITY_H

#include <stdbool.h>
#include <stdint.h>

typedef struct bs_visibility {
    bool event_hidden; /* SDL's last window event hid it */
    bool minimized;    /* the OS says minimised */
    bool display_off;  /* the console's display is off */
} bs_visibility;

/* Feed an SDL window event: `shows` true for SHOWN, RESTORED, EXPOSED and
 * MAXIMIZED, false for HIDDEN, MINIMIZED and OCCLUDED. */
void bs_visibility_event(bs_visibility *v, bool shows);
bool bs_visibility_hidden(const bs_visibility *v);

/* GUID_CONSOLE_DISPLAY_STATE's value: 0 off, 1 on, 2 dimmed. True for off;
 * anything unknown counts as on, so drawing never stops on a guess. */
bool bs_visibility_display_state_off(uint32_t state);

/* Why the window can't be seen, for the log and the core's "not
 * presenting" (a static string): "the display is off", "the window is
 * minimised" or "the window is hidden", in that order of precedence. */
const char *bs_visibility_why(const bs_visibility *v);

#endif
