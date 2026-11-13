#include "ui/renderer.h"

#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "ui/accent.h"
#include "ui/gfx.h"
#include "ui/help_overlay.h"
#include "ui/hit.h"
#include "ui/rail.h"
#include "ui/screens/painter.h"
#include "ui/text.h"
#include "ui/toast.h"
#include "ui/textures.h"
#include "ui/tween.h"

struct bs_renderer {
    bs_text *text;
    bs_textures *textures; /* art, keyed by image handle */
    void *state[BS_SCREEN_KIND_COUNT]; /* each painter's own state */
    bool have_model;
    uint64_t revision;
    int top_kind;      /* the content screen's kind (topmost non-overlay); -1 = none */
    int depth;         /* its index in the stack when it was seen */
    bs_tween fade;     /* 0..1 screen fade-in */
    int overlay_kind;  /* -1 = no overlay */
    bs_tween overlay_fade; /* 0..1: the dim and the overlay fade in together */
    bs_rail_paint *rail;
    bool help;           /* the keys overlay was up at the last update (ticket 36) */
    bs_tween help_fade;  /* 0..1: it fades in over everything */
};

/* How dark the screen beneath an overlay gets: drawn at ~40%. */
#define OVERLAY_DIM 0.6f

bs_renderer *bs_renderer_create(const char *font_dir, const char *art_dir, struct bs_art_store *art_store,
                                char **error)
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
    r->textures = bs_textures_create(art_dir, art_store);
    for (int k = 0; k < BS_SCREEN_KIND_COUNT; k++)
        r->state[k] = bs_painter_for((bs_screen_kind)k)->create();
    r->rail = bs_rail_paint_create();
    r->top_kind = -1;
    r->overlay_kind = -1;
    bs_tween_snap(&r->fade, 1);
    bs_tween_snap(&r->overlay_fade, 1);
    bs_tween_snap(&r->help_fade, 1);
    return r;
}

bool bs_renderer_prewarm(bs_renderer *r)
{
    if (bs_gfx_prewarm())
        return true;
    const char *exp = getenv("BIGSCREEN_EXP_GLYPH_PREWARM");
    return !(exp && strcmp(exp, "0") == 0) && bs_text_prewarm(r->text, 2.0);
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
    /* The keys overlay fades in and goes at once, like an overlay. */
    if (model->help.active && !r->help) {
        bs_tween_snap(&r->help_fade, 0);
        bs_tween_retarget(&r->help_fade, 1, now_ms, BS_SCREEN_FADE_MS);
    }
    r->help = model->help.active;
    /* An overlay opening or closing leaves the screen beneath alone. */
    const bs_model_screen *content = bs_model_content(model);
    /* The playback screen over the screens beneath keeps their art, and
     * going makes the storage the way back needs before its first frame
     * (ticket 41). That time isn't the fade's: it starts after. */
    bool playback = content && content->kind == BS_SCREEN_playback;
    now_ms += bs_textures_cover(r->textures, playback);
    if (!content) {
        r->top_kind = -1;
    } else {
        /* A different content screen (pushed, popped or replaced) fades in. */
        bool entered = (int)content->kind != r->top_kind || model->content_screen != r->depth;
        if (entered) {
            r->top_kind = (int)content->kind;
            r->depth = model->content_screen;
            bs_tween_snap(&r->fade, 0);
            bs_tween_retarget(&r->fade, 1, now_ms, BS_SCREEN_FADE_MS);
        }
        bs_painter_for(content->kind)->update(r->state[content->kind], model, now_ms, entered);
    }
    if (!model->overlay.active) {
        r->overlay_kind = -1; /* closes at once: focus is back beneath */
    } else {
        bs_screen_kind kind = model->overlay.kind;
        bool entered = (int)kind != r->overlay_kind;
        if (entered) {
            r->overlay_kind = (int)kind;
            bs_tween_snap(&r->overlay_fade, 0);
            bs_tween_retarget(&r->overlay_fade, 1, now_ms, BS_SCREEN_FADE_MS);
        }
        bs_painter_for(kind)->update(r->state[kind], model, now_ms, entered);
    }
    return true;
}

/* Tweens only, without pending uploads. */
static double tweens_end(const bs_renderer *r, double now_ms)
{
    double end = bs_tween_active(&r->fade, now_ms) ? bs_tween_end_ms(&r->fade) : -1;
    if (bs_tween_active(&r->overlay_fade, now_ms) && bs_tween_end_ms(&r->overlay_fade) > end)
        end = bs_tween_end_ms(&r->overlay_fade);
    if (r->help && bs_tween_active(&r->help_fade, now_ms) && bs_tween_end_ms(&r->help_fade) > end)
        end = bs_tween_end_ms(&r->help_fade);
    double rail_end = bs_rail_paint_animations_end(r->rail, now_ms);
    if (rail_end > end)
        end = rail_end;
    const int kinds[] = {r->top_kind, r->overlay_kind};
    for (size_t i = 0; i < 2; i++) {
        if (kinds[i] < 0)
            continue;
        double e = bs_painter_for((bs_screen_kind)kinds[i])->animations_end(r->state[kinds[i]], now_ms);
        if (e > end)
            end = e;
    }
    return end;
}

void bs_renderer_draw(bs_renderer *r, const bs_screen_model *model, int fb_w, int fb_h, double now_ms)
{
    bs_accent_use(model->accent); /* the config's [ui] accent (Windows ticket 33) */
    /* Art uploads first, under the per-frame budget: tight while something
     * moves, so an upload never costs a vsync. */
    bool animating = tweens_end(r, now_ms) > now_ms;
    bs_textures_set_framebuffer(r->textures, fb_w, fb_h);
    bs_textures_begin_frame(r->textures, now_ms, animating ? BS_UPLOAD_BUDGET_ANIMATING_MS : BS_UPLOAD_BUDGET_IDLE_MS);
    bs_hits_begin(model->revision); /* the painters and the rail report where items go (hit.h) */
    /* Playback: the loop has rendered the video into the framebuffer, so
     * the UI goes over it, and the rail stays away. */
    bool playback = r->top_kind == BS_SCREEN_playback;
    if (playback && model->playback.video)
        bs_gfx_begin_over(fb_w, fb_h, bs_view_fit(fb_w, fb_h));
    else
        bs_gfx_begin(fb_w, fb_h, bs_view_fit(fb_w, fb_h), BS_COLOR_BG);
    bs_paint_ctx ctx = {.text = r->text, .now_ms = now_ms, .textures = r->textures};
    bool rail = !playback && r->top_kind != BS_SCREEN_error_page && r->top_kind != BS_SCREEN_library_wait;
    /* The rail's open drawer hides what's under its solid panel: the
     * backdrop needn't be drawn there. */
    bs_rect panel;
    if (rail && bs_rail_paint_panel(r->rail, now_ms, &panel))
        bs_gfx_set_occluder(&panel);
    /* An overlay: everything beneath comes out dimmed (and darkened by the
     * overlay's scrim), as if both were drawn over it, without the two
     * full-screen passes (gfx.h). */
    float overlay_a = r->overlay_kind >= 0 ? (float)bs_tween_value(&r->overlay_fade, now_ms) : 0;
    if (r->overlay_kind >= 0) {
        bs_gfx_tint tint = {.dim_rect = {0, 0, BS_CANVAS_W, BS_CANVAS_H}, .dim_alpha = OVERLAY_DIM * overlay_a};
        const bs_painter *op = bs_painter_for((bs_screen_kind)r->overlay_kind);
        float scrim_alpha = 0;
        if (op->scrim && op->scrim(model, &tint.scrim_rect, &tint.scrim_radius, &tint.scrim_soft, &scrim_alpha))
            tint.scrim_alpha = scrim_alpha * overlay_a;
        bs_gfx_set_tint(&tint);
    }
    if (r->top_kind >= 0) {
        bs_gfx_set_alpha((float)bs_tween_value(&r->fade, now_ms));
        bs_painter_for((bs_screen_kind)r->top_kind)->draw(r->state[r->top_kind], model, &ctx);
    }
    /* Chrome: the rail sits over every screen and does not fade with them. */
    bs_gfx_set_alpha(1);
    bs_gfx_prof_layer(BS_GFX_LAYER_RAIL);
    if (rail)
        bs_rail_paint_draw(r->rail, model, r->text, now_ms);
    /* The Notice toast is chrome too, and never over a film. */
    /* Nor over "Getting your library…", whose failed variant already lists
     * the same reasons in full. */
    if (!playback && r->top_kind != BS_SCREEN_library_wait)
        bs_toast_draw(r->text, model);
    bs_gfx_prof_layer(BS_GFX_LAYER_AUTO);
    /* Then the overlay over the dimmed screen, fading in with the dim. */
    if (r->overlay_kind >= 0) {
        bs_gfx_set_tint(NULL);
        bs_gfx_set_alpha(overlay_a);
        bs_gfx_prof_layer(BS_GFX_LAYER_OVERLAY);
        bs_painter_for((bs_screen_kind)r->overlay_kind)->draw(r->state[r->overlay_kind], model, &ctx);
        bs_gfx_prof_layer(BS_GFX_LAYER_AUTO);
        bs_gfx_set_alpha(1);
    }
    /* The keys overlay (Windows ticket 36) over all of it, a film included. */
    if (r->help) {
        bs_gfx_set_alpha((float)bs_tween_value(&r->help_fade, now_ms));
        bs_gfx_prof_layer(BS_GFX_LAYER_OVERLAY);
        bs_help_overlay_draw(r->text, model);
        bs_gfx_prof_layer(BS_GFX_LAYER_AUTO);
        bs_gfx_set_alpha(1);
    }
    bs_gfx_end();
    bs_textures_end_frame(r->textures);
}

double bs_renderer_animations_end(const bs_renderer *r, double now_ms)
{
    double end = tweens_end(r, now_ms);
    /* Decoded art waiting for upload keeps frames coming, unless it is
     * pumped between frames (bs_renderer_pump_uploads). */
    if (!bs_textures_pumping(r->textures) && bs_textures_uploads_pending(r->textures) && end < now_ms + 1)
        end = now_ms + 1;
    return end;
}

bool bs_renderer_uploads_pending(const bs_renderer *r)
{
    return bs_textures_pumping(r->textures) && bs_textures_uploads_pending(r->textures);
}

bool bs_renderer_pump_uploads(bs_renderer *r, double now_ms)
{
    return bs_textures_pump(r->textures, now_ms, BS_UPLOAD_BUDGET_IDLE_MS);
}

void bs_renderer_first_frame_shown(bs_renderer *r) { bs_textures_first_frame_shown(r->textures); }

bool bs_renderer_art_ready(bs_renderer *r, const char *handle) { return bs_textures_art_ready(r->textures, handle); }

bs_textures *bs_renderer_textures(bs_renderer *r) { return r->textures; }

void bs_renderer_set_artwork(bs_renderer *r, struct bs_artwork *artwork) { bs_textures_set_artwork(r->textures, artwork); }
