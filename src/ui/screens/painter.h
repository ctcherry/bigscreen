/*
 * One painter per screen kind: how the renderer draws that screen from the
 * Screen Model. Each lives in src/ui/screens/<name>.c as
 * `bs_painter_<name>` and is picked up automatically from the core's
 * screen_list.h (see painters.c), so a new core screen doesn't link until it
 * has a painter.
 *
 * Painters read only the Screen Model. Their presentation tweens (focus
 * slide, scroll) live in their own state, run on the loop's monotonic clock
 * and report when they end, so the loop knows when it may sleep again.
 */
#ifndef BS_UI_PAINTER_H
#define BS_UI_PAINTER_H

#include <stdbool.h>

#include "core/screen_model.h"
#include "ui/text.h"
#include "ui/textures.h"

/* Focus outline slide and the grid scroll that goes with it. */
#define BS_FOCUS_SLIDE_MS 120.0

typedef struct bs_paint_ctx {
    bs_text *text;
    double now_ms;
    /* Art by image handle (textures.h): get what is drawn, prefetch what is
     * near. Art arriving fades in over BS_ART_FADE_MS (a presentation tween,
     * ADR 0010), reported through animations_end. */
    bs_textures *textures;
} bs_paint_ctx;

typedef struct bs_painter {
    const char *name;
    void *(*create)(void);
    void (*destroy)(void *state);
    /* A new model revision while this screen is on top. `entered` is true
     * the first time (or after another screen was on top): snap, don't
     * slide. */
    void (*update)(void *state, const bs_screen_model *model, double now_ms, bool entered);
    void (*draw)(void *state, const bs_screen_model *model, bs_paint_ctx *ctx);
    /* Monotonic ms when its running animations end, or -1 if none run. */
    double (*animations_end)(const void *state, double now_ms);
    /* Overlays only, optional: the soft scrim the overlay sits on (as
     * bs_gfx_soft_rect, black at *alpha before the overlay's fade). The
     * renderer darkens the screen beneath with it (bs_gfx_set_tint) rather
     * than the painter drawing it. false = none. */
    bool (*scrim)(const bs_screen_model *model, bs_rect *rect, float *radius, float *soft, float *alpha);
} bs_painter;

#define BS_SCREEN(name) extern const bs_painter bs_painter_##name;
#include "core/screens/screen_list.h"
#undef BS_SCREEN

/* NULL for an out-of-range kind. */
const bs_painter *bs_painter_for(bs_screen_kind kind);

#endif
