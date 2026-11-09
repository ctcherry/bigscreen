/*
 * The Renderer (spec module 16): draws the Screen Model, and nothing else,
 * in direction A ("Cinematic quiet"). It never reads the stores or the core's
 * internals; each screen kind has a painter in src/ui/screens/.
 *
 * Animation ownership: presentation-only tweens live here (focus slide,
 * scroll, screen fade-in, later art fades); the core keeps behavioural
 * timers only. The loop asks bs_renderer_animations_end when it may sleep.
 */
#ifndef BS_UI_RENDERER_H
#define BS_UI_RENDERER_H

#include <stdbool.h>

#include "core/screen_model.h"

#define BS_SCREEN_FADE_MS 150.0

typedef struct bs_renderer bs_renderer;

/* Needs the GL context current. NULL + *error on failure. */
bs_renderer *bs_renderer_create(const char *font_dir, char **error);
void bs_renderer_destroy(bs_renderer *r);

/* Notes a model. Returns true when it differs from the last one (so a frame
 * is due), starting any tweens the change implies. */
bool bs_renderer_update(bs_renderer *r, const bs_screen_model *model, double now_ms);
/* Draws one frame of the last model into the current framebuffer. */
void bs_renderer_draw(bs_renderer *r, const bs_screen_model *model, int fb_w, int fb_h, double now_ms);
/* Monotonic ms when the last running animation ends, or -1 if none. */
double bs_renderer_animations_end(const bs_renderer *r, double now_ms);

#endif
