/* Putting the backdrop's layers (backdrop.h) on screen. */
#include "ui/backdrop.h"

#include <math.h>

#include "ui/gfx.h"
#include "ui/textures.h"

/* The stand-in: the poster card (480x720 with mipmaps) sampled at a coarse
 * mip level, so it comes out blurred like the no-fanart fallback, and
 * darkened about as much as that fallback is on average (artwork.c bakes
 * 0.45 times the left/bottom shade). One texture fetch a pixel, as the
 * fanart costs (ticket 27's frame budget). */
#define STANDIN_LOD 3.5f
#define STANDIN_SHADE 0.32f

static const bs_texture *texture_of(bs_textures *textures, const char *handle, bool standin)
{
    return handle ? bs_textures_get(textures, handle, standin ? BS_ART_CARD : BS_ART_BACKDROP) : NULL;
}

/* The level as blurred as STANDIN_LOD of a 480-wide poster, whatever size
 * the card was decoded at (textures.h fits it to the framebuffer). */
static float standin_lod(const bs_texture *t)
{
    float lod = STANDIN_LOD + log2f((float)t->w / (float)BS_ART_POSTER_W);
    return lod > 0.01f ? lod : 0.01f;
}

static void draw_layer(const bs_texture *t, bool standin, float opacity)
{
    if (t)
        bs_gfx_backdrop(t->id, t->w, t->h, opacity, standin ? STANDIN_SHADE : 1, standin ? standin_lod(t) : 0);
}

void bs_backdrop_draw(bs_backdrop *b, bs_textures *textures, double now_ms)
{
    /* Asking for the target also starts loading it; the stand-in is asked
     * for only while the target isn't there. */
    bool ready = texture_of(textures, b->wanted, false) != NULL;
    bool standin_ready = !ready && b->standin && texture_of(textures, b->standin, true) != NULL;
    bs_backdrop_layers layers;
    bs_backdrop_step(b, now_ms, ready, standin_ready, &layers);
    draw_layer(texture_of(textures, layers.under, layers.under_standin), layers.under_standin, 1);
    draw_layer(texture_of(textures, layers.over, layers.over_standin), layers.over_standin, layers.over_alpha);
}
