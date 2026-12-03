/*
 * The accent colour (Windows ticket 33): focus rings and their glow,
 * progress and Resume bars, the primary button's fill, the letter strip's
 * pill, the rail's bar and dots. One colour, the config's [ui] accent
 * through the Screen Model; every shade is derived from it by the ratio
 * that shade had to the amber, so the default draws exactly what the
 * amber did.
 *
 * The renderer sets it each frame from the model (bs_accent_use); before
 * that, and in the `keys` window (no core), it is the default amber.
 * Main thread only.
 */
#ifndef BS_UI_ACCENT_H
#define BS_UI_ACCENT_H

#include "core/rgb.h"
#include "ui/gfx.h"

/* The colour to draw with from now on. Cheap when it hasn't changed. */
void bs_accent_use(bs_rgb accent);

/* The accent, opaque. */
bs_color bs_accent(void);
/* The accent at `alpha` (the grid header's selected filter: 0.22). */
bs_color bs_accent_tint(float alpha);
/* A darker shade of the accent. Buttons and bars were its gradient's lower
 * stop until they went flat (HDR banding); nothing draws with it now. */
bs_color bs_accent_low(void);
/* Text and icons drawn on a filled accent: dark or light, whichever
 * stands out more (bs_accent_on_of). */
bs_color bs_accent_on(void);

/* ---- Pure (tested in tests/ui/test_accent.c) ---- */

bs_color bs_accent_color_of(bs_rgb accent);
/* The low shade: each channel times what the amber's low shade
 * {0.95, 0.66, 0.30} was of the amber {1.0, 0.74, 0.36}, worked so that
 * the amber gives the old constant exactly. */
bs_color bs_accent_low_of(bs_rgb accent);
/* WCAG relative luminance, 0 (black) to 1 (white). */
double bs_rgb_luminance(bs_rgb c);
/* BS_COLOR_BG or BS_COLOR_TEXT, whichever has the higher WCAG contrast
 * ratio with the accent (dark on a tie). The amber gives BS_COLOR_BG, as
 * it always had. */
bs_color bs_accent_on_of(bs_rgb accent);

/* The rail's icons (ticket 59). The current section's icon, and the
 * focused one in the open drawer, is neutral white, never the accent: the
 * bar left of it and the focus ring carry the accent. The others are the
 * same white, dimmed. The Notices dot is the accent itself; nothing is
 * drawn on it, so it needs no light/dark flip. */
#define BS_RAIL_ICON_LIT ((bs_color){1, 1, 1, 1})
#define BS_RAIL_ICON_DIM ((bs_color){1, 1, 1, 0.6f})
bs_color bs_rail_icon_color_of(bs_rgb accent, bool notices, bool lit);

/* The rail's labels (ticket 59b) follow the icons: the current or focused
 * row's label is full white, the others the same white at 0.75, a touch
 * brighter than the 0.6 icons since text is thin. Never the accent. */
#define BS_RAIL_LABEL_LIT ((bs_color){1, 1, 1, 1})
#define BS_RAIL_LABEL_DIM ((bs_color){1, 1, 1, 0.75f})
bs_color bs_rail_label_color_of(bool lit);

#endif
