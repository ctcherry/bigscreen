/*
 * The full-screen backdrop behind a page (Movie page now; Home and the
 * Series page later): the focused Title's fanart, dimmed and darkened
 * toward the left and bottom at decode time (the BS_ART_BACKDROP variant),
 * or the poster's blurred, darkened fallback when there's no fanart.
 *
 * Changing Title cross-fades over BS_BACKDROP_FADE_MS once the new image is
 * on the GPU; until then the previous one stays (wayfinder 05: the
 * background keeps the previous image until the new one is ready). Once a
 * fade ends only the new image is drawn: the outgoing one costs no more GPU
 * time (spec, Further Notes → GPU headroom). A target that changes again
 * mid-fade waits for the running fade to finish, so at most two
 * full-screen images are ever drawn. The fade is a presentation tween (ADR
 * 0010) reported through bs_backdrop_animations_end.
 *
 * The state machine (bs_backdrop_step) is pure, in bigscreen_ui_math, and
 * unit-tested; bs_backdrop_draw (backdrop_draw.c) puts its layers on screen.
 * Main thread only, like the painters that own one.
 */
#ifndef BS_UI_BACKDROP_H
#define BS_UI_BACKDROP_H

#include <stdbool.h>

#include "core/screen_model.h"

#define BS_BACKDROP_FADE_MS 300.0

typedef struct bs_backdrop {
    char *wanted;   /* the latest target handle; NULL = keep what's shown */
    char *shown;    /* drawn at full opacity; NULL = only the background */
    char *incoming; /* fading in over `shown`; NULL = no fade */
    double fade_t0;
} bs_backdrop;

/* What to draw this frame, bottom first. A NULL handle draws nothing. */
typedef struct bs_backdrop_layers {
    const char *under; /* at full opacity */
    const char *over;  /* at over_alpha, on top */
    float over_alpha;
} bs_backdrop_layers;

/* The handle whose BS_ART_BACKDROP variant backs a Title with these image
 * handles (bs_model_info.images or bs_model_item.images): the fanart, else
 * the poster (the pipeline makes the poster's blurred backdrop when the
 * Title has no fanart). NULL when there's neither. */
const char *bs_backdrop_handle(char *const images[BS_IMAGE_ROLE_COUNT]);

void bs_backdrop_clear(bs_backdrop *b);
/* Forgets what was shown, so the next image fades in from the background
 * (a page opening, rather than focus moving within one). */
void bs_backdrop_reset(bs_backdrop *b);
/* The image to show next (a bs_backdrop_handle result); copied. NULL
 * keeps the current target. */
void bs_backdrop_set(bs_backdrop *b, const char *handle);
/* Advances to `now_ms`. `wanted_ready` says whether the target's texture
 * is on the GPU. Fills the layers to draw. */
void bs_backdrop_step(bs_backdrop *b, double now_ms, bool wanted_ready, bs_backdrop_layers *out);
/* When the running cross-fade ends, or -1. */
double bs_backdrop_animations_end(const bs_backdrop *b, double now_ms);

/* Steps and draws over the whole canvas at the current screen alpha
 * (backdrop_draw.c; needs the renderer). */
struct bs_textures;
void bs_backdrop_draw(bs_backdrop *b, struct bs_textures *textures, double now_ms);

#endif
