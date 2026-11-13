/*
 * The Renderer (spec module 16): draws the Screen Model, and nothing else,
 * in direction A ("Cinematic quiet"). It never reads the stores or the core's
 * internals; each screen kind has a painter in src/ui/screens/.
 *
 * It paints the content screen (the topmost non-overlay one), then the
 * rail, then, when an overlay is up, a dim over both and the overlay's
 * painter on top. During playback the loop renders the video into the
 * framebuffer first (model->playback.video); the renderer then draws over
 * it without clearing, and without the rail.
 *
 * Animation ownership: presentation-only tweens live here (focus slide,
 * scroll, screen fade-in, art fade-ins); the core keeps behavioural
 * timers only. The loop asks bs_renderer_animations_end when it may sleep.
 */
#ifndef BS_UI_RENDERER_H
#define BS_UI_RENDERER_H

#include <stdbool.h>

#include "core/screen_model.h"

#define BS_SCREEN_FADE_MS 150.0
/* Art texture uploads per frame (spec module 10) when the loop uploads
 * (Windows' default: textures.h): the loop's CPU time plus the GPU time
 * the uploads are estimated to take, in ms. Tight enough that a frame with
 * uploads stays within half a 60 Hz vsync (8.33 ms) also when nothing
 * moves, as a bench phase counts every frame (ticket 24). */
#define BS_UPLOAD_BUDGET_ANIMATING_MS 1.0
#define BS_UPLOAD_BUDGET_IDLE_MS 3.0

typedef struct bs_renderer bs_renderer;
struct bs_artwork;

struct bs_art_store;

/* Needs the GL context current. art_dir (the Artwork Pipeline's cache, may
 * be NULL) is where the texture cache finds art, read through art_store
 * (NULL = the files). NULL + *error on failure. */
bs_renderer *bs_renderer_create(const char *font_dir, const char *art_dir, struct bs_art_store *art_store,
                                char **error);
void bs_renderer_destroy(bs_renderer *r);

/* Notes a model. Returns true when it differs from the last one (so a frame
 * is due), starting any tweens the change implies. */
bool bs_renderer_update(bs_renderer *r, const bs_screen_model *model, double now_ms);
/* Draws one frame of the last model into the current framebuffer. */
void bs_renderer_draw(bs_renderer *r, const bs_screen_model *model, int fb_w, int fb_h, double now_ms);
/* Monotonic ms when the last running animation ends, or -1 if none. With
 * BIGSCREEN_UPLOAD_PUMP=0, art waiting to upload counts as an animation
 * ending next millisecond. */
double bs_renderer_animations_end(const bs_renderer *r, double now_ms);
/* Art uploads between frames (textures.h): while they are pending, the
 * loop calls bs_renderer_pump_uploads every BS_UPLOAD_PUMP_MS
 * (loop_rules.h) without drawing, and draws when it returns true (art on
 * screen is ready). Not pending with BIGSCREEN_UPLOAD_PUMP=0: then uploads
 * keep frames coming. */
bool bs_renderer_uploads_pending(const bs_renderer *r);
bool bs_renderer_pump_uploads(bs_renderer *r, double now_ms);
/* The Artwork Pipeline (may be NULL), which art on screen and not made yet
 * asks to hurry (textures.h). */
void bs_renderer_set_artwork(bs_renderer *r, struct bs_artwork *artwork);
/* Idle work ahead of need, a few ms at a time (the loop calls it while
 * idle after the first frame): the base-pass programs (bs_gfx_prewarm),
 * then common glyphs (bs_text_prewarm). True while there is more. */
bool bs_renderer_prewarm(bs_renderer *r);
/* The first frame is on screen (the loop calls it once, after its swap
 * and the cold start's marks): storage for the first cards' art
 * (bs_textures_first_frame_shown). */
void bs_renderer_first_frame_shown(bs_renderer *r);
/* The Artwork Pipeline finished this handle: look for its files again.
 * True when a frame is due for it (bs_textures_art_ready). */
bool bs_renderer_art_ready(bs_renderer *r, const char *handle);
/* Its art texture cache (for --bench's counts). */
struct bs_textures *bs_renderer_textures(bs_renderer *r);

#endif
