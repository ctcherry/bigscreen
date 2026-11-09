/*
 * The full-screen backdrop behind a page (Home, the Movie and Series
 * pages, Search, the hold and end screens): the focused Title's fanart,
 * dimmed and darkened toward the left and bottom at decode time (the
 * BS_ART_BACKDROP variant), or the poster's blurred, darkened fallback when
 * there's no fanart. It covers the whole window, scaled to cover and
 * cropped, whatever the window's aspect (ticket 30): only the canvas is
 * letterboxed.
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
 * The stand-in (ticket 30): when the target's backdrop isn't on the GPU
 * BS_BACKDROP_STANDIN_DELAY_MS after it was set (its fanart isn't made
 * yet, rather than just loading from disk), the Title's poster card is
 * shown instead, cover-scaled, blurred (a coarse mip level) and darkened,
 * the way the no-fanart fallback looks; the backdrop cross-fades in over it
 * when it arrives.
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
/* How long a target's backdrop may take to load before the stand-in shows:
 * a cached one loads well within it, so a page opening doesn't flash the
 * poster. */
#define BS_BACKDROP_STANDIN_DELAY_MS 250.0

/* One image the backdrop shows: a handle's backdrop variant, or (standin)
 * its poster card drawn as the stand-in. */
typedef struct bs_backdrop_image {
    char *handle; /* NULL = none */
    bool standin;
} bs_backdrop_image;

typedef struct bs_backdrop {
    char *wanted;   /* the latest target handle; NULL = keep what's shown */
    char *standin;  /* the target Title's poster handle, for the stand-in; NULL = none */
    bs_backdrop_image shown;    /* drawn at full opacity; no handle = only the background */
    bs_backdrop_image incoming; /* fading in over `shown`; no handle = no fade */
    double fade_t0;
    bool wanted_new;      /* the target changed: its clock starts at the next step */
    double wanted_t0;     /* when the target was first stepped */
    bool standin_waiting; /* the stand-in is due at standin_due: a frame is needed then */
    double standin_due;
} bs_backdrop;

/* What to draw this frame, bottom first. A NULL handle draws nothing. */
typedef struct bs_backdrop_layers {
    const char *under; /* at full opacity */
    bool under_standin;
    const char *over;  /* at over_alpha, on top */
    bool over_standin;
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
/* The image to show next (a bs_backdrop_handle result) and the poster
 * handle for its stand-in (may be NULL); both copied. A NULL handle keeps
 * the current target (and stand-in). */
void bs_backdrop_set(bs_backdrop *b, const char *handle, const char *standin);
/* bs_backdrop_set for a Title's image handles. */
void bs_backdrop_set_images(bs_backdrop *b, char *const images[BS_IMAGE_ROLE_COUNT]);
/* Advances to `now_ms`. `wanted_ready` says whether the target's backdrop
 * texture is on the GPU, `standin_ready` whether its stand-in's is. Fills
 * the layers to draw. */
void bs_backdrop_step(bs_backdrop *b, double now_ms, bool wanted_ready, bool standin_ready, bs_backdrop_layers *out);
/* When the running cross-fade ends, or a waiting stand-in is due; -1 when
 * neither. */
double bs_backdrop_animations_end(const bs_backdrop *b, double now_ms);

/* Steps and draws over the whole window at the current screen alpha
 * (backdrop_draw.c; needs the renderer). */
struct bs_textures;
void bs_backdrop_draw(bs_backdrop *b, struct bs_textures *textures, double now_ms);

#endif
