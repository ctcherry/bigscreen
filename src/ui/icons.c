/* Vector icons drawn from coverage rasterised once per size; see icons.h. */
#include "ui/icons.h"

#include <epoxy/gl.h>
#include <math.h>
#include <stdlib.h>

#include "core/log.h"
#include "core/util.h"

#define ICON_ATLAS 512
#define ICON_SLOTS 32
#define ICON_GAP 1

typedef struct slot {
    bs_icon icon;
    float px_scale; /* pixels per icon unit */
    int x, y, w, h; /* in the atlas */
    int x0, y0;     /* the bitmap's top-left pixel from the icon's centre */
} slot;

static struct {
    GLuint tex;
    float view_scale;
    slot slots[ICON_SLOTS];
    int count;
    int shelf_x, shelf_y, shelf_h;
    long rasterised;
} I;

/* Forgets every icon; the next ones go from the atlas's top left. Queued
 * quads still sample the old ones, so they are drawn first. */
static void clear(void)
{
    if (I.count)
        bs_gfx_flush();
    I.count = 0;
    I.shelf_x = I.shelf_y = I.shelf_h = 0;
}

static bool make_texture(void)
{
    if (I.tex)
        return true;
    glGenTextures(1, &I.tex);
    if (!I.tex)
        return false;
    glBindTexture(GL_TEXTURE_2D, I.tex);
    /* Drawn 1:1 on whole pixels: each texel is one pixel. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    unsigned char *zero = bs_xcalloc(ICON_ATLAS, ICON_ATLAS);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, ICON_ATLAS, ICON_ATLAS, 0, GL_RED, GL_UNSIGNED_BYTE, zero);
    free(zero);
    return true;
}

/* Room for a w x h bitmap on the shelves, or false. */
static bool place(int w, int h, int *x, int *y)
{
    if (I.shelf_x + w > ICON_ATLAS) {
        I.shelf_y += I.shelf_h + ICON_GAP;
        I.shelf_x = I.shelf_h = 0;
    }
    if (w > ICON_ATLAS || I.shelf_y + h > ICON_ATLAS)
        return false;
    *x = I.shelf_x;
    *y = I.shelf_y;
    I.shelf_x += w + ICON_GAP;
    if (h > I.shelf_h)
        I.shelf_h = h;
    return true;
}

static const slot *icon_slot(bs_icon icon, float px_scale)
{
    for (int i = 0; i < I.count; i++)
        if (I.slots[i].icon == icon && fabsf(I.slots[i].px_scale - px_scale) < 1e-4f)
            return &I.slots[i];
    if (!make_texture())
        return NULL;
    bs_icon_geom g;
    bs_icon_layout(icon, px_scale, &g);
    int x0, y0, x1, y1;
    bs_icon_bounds(&g, &x0, &y0, &x1, &y1);
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0)
        return NULL;
    int ax, ay;
    if (I.count >= ICON_SLOTS || !place(w, h, &ax, &ay)) {
        clear();
        if (!place(w, h, &ax, &ay)) {
            BS_LOG_W("ui", "an icon %dx%d px is bigger than its atlas; not drawn", w, h);
            return NULL;
        }
    }
    unsigned char *px = bs_xcalloc((size_t)w, (size_t)h);
    bs_icon_raster(&g, x0, y0, w, h, px);
    glBindTexture(GL_TEXTURE_2D, I.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, ax, ay, w, h, GL_RED, GL_UNSIGNED_BYTE, px);
    free(px);
    I.rasterised++;
    slot *s = &I.slots[I.count++];
    *s = (slot){icon, px_scale, ax, ay, w, h, x0, y0};
    return s;
}

void bs_icon_draw(bs_icon icon, float cx, float cy, float size, bs_color c)
{
    bs_view v = bs_gfx_view();
    if (v.scale != I.view_scale) {
        clear(); /* a new window size: every icon again, at the new scale */
        I.view_scale = v.scale;
    }
    const slot *s = icon_slot(icon, v.scale * size);
    if (!s)
        return;
    /* The icon's centre on a whole pixel, so the snapped strokes stay on
     * pixel boundaries wherever it is drawn (a fractional animation
     * moves the whole icon a pixel at a time, never one stroke). */
    float px = roundf(cx * v.scale + v.off_x) + (float)s->x0;
    float py = roundf(cy * v.scale + v.off_y) + (float)s->y0;
    float k = 1.0f / ICON_ATLAS;
    bs_gfx_mask(I.tex, px, py, (float)s->w, (float)s->h, (float)s->x * k, (float)s->y * k, (float)(s->x + s->w) * k,
                (float)(s->y + s->h) * k, c);
}

void bs_icons_release(void)
{
    if (I.rasterised)
        BS_LOG_D("ui", "icons: %ld rasterised", I.rasterised);
    if (I.tex)
        glDeleteTextures(1, &I.tex);
    I.tex = 0;
    I.count = 0;
    I.view_scale = 0;
    I.shelf_x = I.shelf_y = I.shelf_h = 0;
    I.rasterised = 0;
}
