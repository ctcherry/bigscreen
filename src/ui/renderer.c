#include "ui/renderer.h"

#include <stdlib.h>

#include "core/util.h"
#include "ui/gfx.h"
#include "ui/rail.h"
#include "ui/screens/painter.h"
#include "ui/text.h"
#include "ui/textures.h"
#include "ui/tween.h"

struct bs_renderer {
    bs_text *text;
    bs_textures *textures; /* art, keyed by image handle */
    void *state[BS_SCREEN_KIND_COUNT]; /* each painter's own state */
    bool have_model;
    uint64_t revision;
    int top_kind;      /* -1 = none */
    size_t depth;      /* stack depth when top_kind was seen */
    bs_tween fade;     /* 0..1 screen fade-in */
    bs_rail_paint *rail;
};

bs_renderer *bs_renderer_create(const char *font_dir, const char *art_dir, char **error)
{
    if (!bs_gfx_init(error))
        return NULL;
    bs_renderer *r = bs_xcalloc(1, sizeof *r);
    r->text = bs_text_create(font_dir, error);
    if (!r->text) {
        bs_gfx_shutdown();
        free(r);
        return NULL;
    }
    r->textures = bs_textures_create(art_dir);
    for (int k = 0; k < BS_SCREEN_KIND_COUNT; k++)
        r->state[k] = bs_painter_for((bs_screen_kind)k)->create();
    r->rail = bs_rail_paint_create();
    r->top_kind = -1;
    bs_tween_snap(&r->fade, 1);
    return r;
}

void bs_renderer_destroy(bs_renderer *r)
{
    if (!r)
        return;
    for (int k = 0; k < BS_SCREEN_KIND_COUNT; k++)
        bs_painter_for((bs_screen_kind)k)->destroy(r->state[k]);
    bs_rail_paint_destroy(r->rail);
    bs_textures_destroy(r->textures);
    bs_text_destroy(r->text);
    bs_gfx_shutdown();
    free(r);
}

bool bs_renderer_update(bs_renderer *r, const bs_screen_model *model, double now_ms)
{
    if (r->have_model && model->revision == r->revision)
        return false;
    r->have_model = true;
    r->revision = model->revision;
    bs_rail_paint_update(r->rail, model, now_ms);
    const bs_model_screen *top = bs_model_top(model);
    if (!top) {
        r->top_kind = -1;
        return true;
    }
    /* A different top screen (pushed, popped or replaced) fades in. */
    bool entered = (int)top->kind != r->top_kind || model->screen_count != r->depth;
    if (entered) {
        r->top_kind = (int)top->kind;
        r->depth = model->screen_count;
        bs_tween_snap(&r->fade, 0);
        bs_tween_retarget(&r->fade, 1, now_ms, BS_SCREEN_FADE_MS);
    }
    bs_painter_for(top->kind)->update(r->state[top->kind], model, now_ms, entered);
    return true;
}

/* Tweens only, without pending uploads. */
static double tweens_end(const bs_renderer *r, double now_ms)
{
    double end = bs_tween_active(&r->fade, now_ms) ? bs_tween_end_ms(&r->fade) : -1;
    double rail_end = bs_rail_paint_animations_end(r->rail, now_ms);
    if (rail_end > end)
        end = rail_end;
    if (r->top_kind >= 0) {
        double e = bs_painter_for((bs_screen_kind)r->top_kind)->animations_end(r->state[r->top_kind], now_ms);
        if (e > end)
            end = e;
    }
    return end;
}

void bs_renderer_draw(bs_renderer *r, const bs_screen_model *model, int fb_w, int fb_h, double now_ms)
{
    /* Art uploads first, under the per-frame budget: tight while something
     * moves, so an upload never costs a vsync. */
    bool animating = tweens_end(r, now_ms) > now_ms;
    bs_textures_begin_frame(r->textures, now_ms, animating ? BS_UPLOAD_BUDGET_ANIMATING_MS : BS_UPLOAD_BUDGET_IDLE_MS);
    bs_gfx_begin(fb_w, fb_h, bs_view_fit(fb_w, fb_h), BS_COLOR_BG);
    if (r->top_kind >= 0) {
        bs_gfx_set_alpha((float)bs_tween_value(&r->fade, now_ms));
        bs_paint_ctx ctx = {.text = r->text, .now_ms = now_ms, .textures = r->textures};
        bs_painter_for((bs_screen_kind)r->top_kind)->draw(r->state[r->top_kind], model, &ctx);
    }
    /* Chrome: the rail sits over every screen and does not fade with them. */
    bs_gfx_set_alpha(1);
    bs_rail_paint_draw(r->rail, model, r->text, now_ms);
    bs_gfx_end();
    bs_textures_end_frame(r->textures);
}

double bs_renderer_animations_end(const bs_renderer *r, double now_ms)
{
    double end = tweens_end(r, now_ms);
    /* Decoded art waiting for upload keeps frames coming. */
    if (bs_textures_uploads_pending(r->textures) && end < now_ms + 1)
        end = now_ms + 1;
    return end;
}

void bs_renderer_art_ready(bs_renderer *r, const char *handle) { bs_textures_art_ready(r->textures, handle); }
