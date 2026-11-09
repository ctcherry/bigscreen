/* Putting the backdrop's layers (backdrop.h) on screen. */
#include "ui/backdrop.h"
#include "ui/gfx.h"
#include "ui/textures.h"

static const bs_rect full = {0, 0, BS_CANVAS_W, BS_CANVAS_H};

void bs_backdrop_draw(bs_backdrop *b, bs_textures *textures, double now_ms)
{
    /* Asking for the target also starts loading it. */
    bool ready = b->wanted && bs_textures_get(textures, b->wanted, BS_ART_BACKDROP);
    bs_backdrop_layers layers;
    bs_backdrop_step(b, now_ms, ready, &layers);
    const bs_texture *under = layers.under ? bs_textures_get(textures, layers.under, BS_ART_BACKDROP) : NULL;
    if (under)
        bs_gfx_image(full, 0, under->id, 1);
    const bs_texture *over = layers.over ? bs_textures_get(textures, layers.over, BS_ART_BACKDROP) : NULL;
    if (over)
        bs_gfx_image(full, 0, over->id, layers.over_alpha);
}
