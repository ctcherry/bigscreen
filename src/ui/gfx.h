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
 * The base pass (ticket 27): full-width, radius-0 images, gradients and
 * rects drawn after bs_gfx_begin and before anything else (a page's
 * backdrop and its scrims) aren't queued as blended quads. They are
 * composited in one pass, opaque over the clear colour (no clear, every
 * pixel written once), by a fragment shader generated for that list of
 * layers. That pass computes the same coverage and interpolation the quads
 * would, so the picture is the same to within 8-bit rounding. A cross-fade's
 * two images are first mixed at their own size, so the 4K pass fetches one
 * texel per pixel. The pass is cut into cells so the coverage is computed
 * only along the layers' edges.
 *
 * Full bleed (ticket 30): the canvas is letterboxed in a window that
 * isn't 16:9, but the window has no bands. bs_gfx_backdrop covers the
 * window, and a radius-0 bs_gfx_rrect or bs_gfx_hgradient (scrims, dims,
 * the rail's drawer) or the tint's dim runs on past the window's edge on
 * each side where its rect reaches the canvas's edge (bs_view_bleed); a
 * gradient keeps its end colours there. Everything else (text, cards,
 * clip rects) stays on the canvas.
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

/* The palette of direction A, "Cinematic quiet". The accent (amber by
 * default, ui/accent.h) is for focus, progress and the primary action
 * only. */
#define BS_COLOR_BG ((bs_color){0.035f, 0.035f, 0.043f, 1})
#define BS_COLOR_TEXT ((bs_color){0.94f, 0.92f, 0.88f, 1})
#define BS_COLOR_TEXT_DIM ((bs_color){0.94f, 0.92f, 0.88f, 0.55f})

/* Where linked programs are saved and loaded from (<cache_dir>/gl), so
 * later starts skip the compiler; NULL = nowhere. With the GL context
 * current, before bs_gfx_init. */
void bs_gfx_set_program_cache(const char *cache_dir);
/* Compiles the shader and creates the buffers. false + *error on failure. */
bool bs_gfx_init(char **error);
void bs_gfx_shutdown(void);

void bs_gfx_begin(int fb_w, int fb_h, bs_view view, bs_color clear);
/* The same, drawing over what is in the framebuffer (the video). */
void bs_gfx_begin_over(int fb_w, int fb_h, bs_view view);
/* Flushes everything drawn since bs_gfx_begin, then leaves GL's defaults
 * for libmpv (render_gl.h): blending off, no program, vertex array, array
 * buffer or 2D texture (units 0-4) bound, unpack alignment 4. */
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
/* A line segment `width` wide with round ends, in canvas units. Icons
 * aren't drawn from these (strokes overlapping at a joint add up their
 * alpha): see icons.h. */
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
/* The same for art known to be opaque (the cards' JPEGs): at full alpha the
 * pixels it covers needn't be drawn beneath it (ticket 42's experiments,
 * BIGSCREEN_EXP_OCCLUDE and BIGSCREEN_EXP_OPAQUE_ART; else as
 * bs_gfx_image). */
void bs_gfx_image_opaque(bs_rect r, float radius, unsigned texture, float opacity);

/* The backdrop: a tex_w x tex_h texture covering the whole window (not
 * just the canvas), scaled to cover and cropped (bs_cover_rect), at
 * `opacity` (times the screen alpha), its colour times `shade`, sampled at
 * mip level `lod` (0 = as usual; higher blurs: the stand-in). The blur
 * needs the base pass; drawn as a quad (after other drawing) it's sharp. */
void bs_gfx_backdrop(unsigned texture, int tex_w, int tex_h, float opacity, float shade, float lod);

/* The tint: everything drawn after it (until NULL, or the frame's end)
 * comes out darkened exactly as if, once drawn, a black dim at dim_alpha
 * over dim_rect, then a soft scrim (as bs_gfx_soft_rect: scrim_rect,
 * scrim_radius, scrim_soft, black at scrim_alpha) were drawn over it. The
 * renderer puts an overlay's dim and scrim on the screen beneath this way,
 * so neither costs a full-screen pass. Alphas are final (the screen alpha
 * isn't applied); scrim_alpha 0 = no scrim. */
typedef struct bs_gfx_tint {
    bs_rect dim_rect;
    float dim_alpha;
    bs_rect scrim_rect;
    float scrim_radius, scrim_soft, scrim_alpha;
} bs_gfx_tint;
void bs_gfx_set_tint(const bs_gfx_tint *tint);

/* Right after bs_gfx_begin: a canvas rect that an opaque fill (alpha 1)
 * will cover later this frame (the rail's open drawer), so the base pass
 * doesn't draw what nobody will see. NULL = none. */
void bs_gfx_set_occluder(const bs_rect *canvas_rect);

/* Links one base-pass program the screens will want and doesn't have yet
 * (the first cross-fade then needn't wait for the compiler). The loop calls
 * it while idle after the first frame; false once there are none left. */
bool bs_gfx_prewarm(void);

/* Frames ended so far (bs_gfx_end): the number of the frame being drawn,
 * for caches that keep what this frame uses. */
long bs_gfx_frame_number(void);
/* The draw calls of the last frame ended (the bench's trace). */
long bs_gfx_last_frame_draws(void);

/* For text.c: the atlas texture and one glyph quad in window pixels. */
void bs_gfx_set_atlas(unsigned texture, int atlas_size);
void bs_gfx_glyph(float px, float py, float pw, float ph, float u0, float v0, float u1, float v1, bs_color c);
/* A single-channel coverage texture's texels (u, v in 0..1) drawn on a
 * quad in window pixels, tinted c (icons.c). It is sampled from a unit of
 * its own, so icons batch with glyphs and shapes. */
void bs_gfx_mask(unsigned texture, float px, float py, float pw, float ph, float u0, float v0, float u1, float v1,
                 bs_color c);
/* Draws what is queued now (before the atlas is rewritten). */
void bs_gfx_flush(void);

/* ---- Per-layer GPU time (dev only: `--bench` with BIGSCREEN_BENCH_LAYERS=1) ----
 * GL timestamp queries after every draw, each draw attributed to a layer:
 * worked out from what is drawn (a full-canvas image is the backdrop, a
 * gradient or soft rect a scrim, glyphs text, the focus ring the ring,
 * other shapes and art the cards), unless the renderer names the layer
 * (the rail, the overlay). While profiling, a layer change
 * flushes, so the batching is a little finer than without. */
typedef enum bs_gfx_layer {
    BS_GFX_LAYER_UPLOAD,   /* art uploads before drawing */
    BS_GFX_LAYER_CLEAR,
    BS_GFX_LAYER_BACKDROP,
    BS_GFX_LAYER_SCRIM,    /* full-screen gradients and scrims */
    BS_GFX_LAYER_CARDS,    /* shapes and art */
    BS_GFX_LAYER_TEXT,
    BS_GFX_LAYER_RING,
    BS_GFX_LAYER_RAIL,     /* the rail and the toast */
    BS_GFX_LAYER_PREMIX,   /* a cross-fade mixed at the images' size (base pass) */
    BS_GFX_LAYER_OVERLAY,
    /* Finer, with BIGSCREEN_BENCH_LAYERS=2 (ticket 42); at 1 each is
     * counted in the layer named after it. */
    BS_GFX_LAYER_BASE_EDGE, /* backdrop: the base pass's cells along the layers' edges */
    BS_GFX_LAYER_STANDIN,   /* backdrop: a base pass with a blurred image (the stand-in) */
    BS_GFX_LAYER_ART,       /* cards: art images */
    BS_GFX_LAYER_ICONS,     /* cards: icon masks */
    /* Not drawn by the frame: the upload thread's batches' GPU time that
     * overlaps the frame's (path A; the frame may wait for it). */
    BS_GFX_LAYER_UPTHREAD,
    BS_GFX_LAYER_COUNT,
    BS_GFX_LAYER_AUTO = -1,
} bs_gfx_layer;

extern const char *const bs_gfx_layer_names[BS_GFX_LAYER_COUNT];

/* The layers BIGSCREEN_BENCH_LAYERS=1 reports; =2 reports them all. */
#define BS_GFX_LAYER_COARSE (BS_GFX_LAYER_OVERLAY + 1)

/* Turns the timestamps on (bench.c, at start-up): level 1 the coarse
 * layers, 2 the finer ones too. */
void bs_gfx_prof_enable(int level);
int bs_gfx_prof_level(void);
bool bs_gfx_prof_enabled(void);
/* Names the layer of what is drawn next; BS_GFX_LAYER_AUTO goes back to
 * working it out. No-op unless profiling. */
void bs_gfx_prof_layer(bs_gfx_layer layer);
/* Around a frame (bench.c's frame hooks); `tag` comes back with the
 * results. */
void bs_gfx_prof_frame_begin(int tag);
void bs_gfx_prof_frame_end(void);
/* Calls `cb` for every finished frame whose results are in, with its tag
 * and the GPU ms per layer. */
void bs_gfx_prof_poll(void (*cb)(void *ctx, int tag, const double ms[BS_GFX_LAYER_COUNT]), void *ctx);
/* True once profiling is on; any thread. */
bool bs_gfx_prof_spans_wanted(void);
/* From the upload thread (any thread): one batch's GPU span, GL
 * timestamps in ns, and its CPU span (bs_mono_ms), including the wait. */
void bs_gfx_prof_upload_span(unsigned long long gpu0, unsigned long long gpu1, double cpu0, double cpu1);
/* Batch k's CPU span (the k-th since the start), for the bench's trace;
 * false if it hasn't happened yet or was overwritten (64 are kept). */
bool bs_gfx_prof_upload_span_cpu(unsigned long long k, double *cpu0, double *cpu1);

#endif
