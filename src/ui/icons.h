/*
 * Drawing the vector icons (icon_shape.h, ticket 35): each is rasterised
 * once per size in window pixels into a small R8 texture of its own,
 * snapped to whole pixels, and drawn as one quad of that coverage, placed
 * on a whole pixel, tinted any colour at any alpha (times the screen
 * alpha). When the view's scale changes the icons are rasterised again.
 *
 * Main thread only, with the GL context current.
 */
#ifndef BS_UI_ICONS_H
#define BS_UI_ICONS_H

#include "ui/gfx.h"
#include "ui/icon_shape.h"

/* The icon centred on canvas (cx, cy), `size` times its usual size. */
void bs_icon_draw(bs_icon icon, float cx, float cy, float size, bs_color c);
/* Deletes the texture (bs_gfx_shutdown, before the context goes). */
void bs_icons_release(void);

#endif
