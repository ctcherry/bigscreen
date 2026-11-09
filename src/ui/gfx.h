/*
 * The GL 3.3 core batch drawer: one shader, one streaming vertex buffer,
 * shapes as signed-distance rounded rectangles (crisp at any scale), glyphs
 * from the R8 atlas, and the focus ring with its glow. Everything is
 * premultiplied alpha.
 *
 * Shape calls take canvas units (logical 1920x1080, see grid_layout.h) and
 * are scaled by the bs_view given to bs_gfx_begin. Glyph quads come in
 * window pixels so text stays pixel-aligned.
 *
 * Main thread only, with the GL context current.
 */
#ifndef BS_UI_GFX_H
#define BS_UI_GFX_H

#include <stdbool.h>

#include "ui/grid_layout.h"

typedef struct bs_color {
    float r, g, b, a; /* straight (not premultiplied) */
} bs_color;

/* The palette of direction A, "Cinematic quiet". Amber is for focus,
 * progress and the primary action only. */
#define BS_COLOR_BG ((bs_color){0.035f, 0.035f, 0.043f, 1})
#define BS_COLOR_TEXT ((bs_color){0.94f, 0.92f, 0.88f, 1})
#define BS_COLOR_TEXT_DIM ((bs_color){0.94f, 0.92f, 0.88f, 0.55f})
#define BS_COLOR_AMBER ((bs_color){1.0f, 0.74f, 0.36f, 1})

/* Compiles the shader and creates the buffers. false + *error on failure. */
bool bs_gfx_init(char **error);
void bs_gfx_shutdown(void);

void bs_gfx_begin(int fb_w, int fb_h, bs_view view, bs_color clear);
/* The same, drawing over what is in the framebuffer (the video). */
void bs_gfx_begin_over(int fb_w, int fb_h, bs_view view);
/* Flushes everything drawn since bs_gfx_begin. */
void bs_gfx_end(void);
bs_view bs_gfx_view(void);

/* Multiplies every colour drawn after it (screen fades). */
void bs_gfx_set_alpha(float alpha);
float bs_gfx_alpha(void);
/* Restricts drawing to a canvas rectangle; NULL lifts it. */
void bs_gfx_clip(const bs_rect *canvas_rect);

/* A plain rectangle with a horizontal gradient (left -> right). */
void bs_gfx_hgradient(bs_rect r, bs_color left, bs_color right);
/* Filled rounded rectangle with a vertical gradient (top -> bottom). */
void bs_gfx_rrect(bs_rect r, float radius, bs_color top, bs_color bottom);
/* A line segment `width` wide with round ends, in canvas units; icons are
 * drawn from these. */
void bs_gfx_line(float x0, float y0, float x1, float y1, float width, bs_color c);
/* A ring `width` wide just outside the rect's edge (radius is the rect's
 * corner radius), then a soft glow fading over `glow` units beyond it. */
void bs_gfx_ring(bs_rect r, float radius, float width, float glow, bs_color c);

/* A filled rounded rectangle whose edge fades out over `soft` units either
 * side: the quiet scrim an overlay's content sits on over the dimmed
 * screen (not a panel: it has no edge). */
void bs_gfx_soft_rect(bs_rect r, float radius, float soft, bs_color c);

/* A GL texture (art, from textures.c) filling the rect with rounded
 * corners, at `opacity` (times the screen alpha). */
void bs_gfx_image(bs_rect r, float radius, unsigned texture, float opacity);

/* For text.c: the atlas texture and one glyph quad in window pixels. */
void bs_gfx_set_atlas(unsigned texture, int atlas_size);
void bs_gfx_glyph(float px, float py, float pw, float ph, float u0, float v0, float u1, float v1, bs_color c);
/* Draws what is queued now (before the atlas is rewritten). */
void bs_gfx_flush(void);

#endif
