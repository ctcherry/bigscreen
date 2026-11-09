/* The backdrop's pure state machine (backdrop.h); drawing is in
 * backdrop_draw.c. */
#include "ui/backdrop.h"

#include <stdlib.h>
#include <string.h>

#include "ui/tween.h"

const char *bs_backdrop_handle(char *const images[BS_IMAGE_ROLE_COUNT])
{
    return images[BS_IMAGE_FANART] ? images[BS_IMAGE_FANART] : images[BS_IMAGE_POSTER];
}

static void set_str(char **field, const char *value)
{
    if (*field == value)
        return;
    char *copy = value ? strdup(value) : NULL;
    if (value && !copy)
        abort();
    free(*field);
    *field = copy;
}

static bool same(const char *a, const char *b) { return a == b || (a && b && strcmp(a, b) == 0); }

void bs_backdrop_clear(bs_backdrop *b)
{
    free(b->wanted);
    free(b->shown);
    free(b->incoming);
    *b = (bs_backdrop){0};
}

void bs_backdrop_reset(bs_backdrop *b)
{
    char *wanted = b->wanted;
    b->wanted = NULL;
    bs_backdrop_clear(b);
    b->wanted = wanted;
}

void bs_backdrop_set(bs_backdrop *b, const char *handle)
{
    if (handle)
        set_str(&b->wanted, handle);
}

void bs_backdrop_step(bs_backdrop *b, double now_ms, bool wanted_ready, bs_backdrop_layers *out)
{
    /* A finished fade: the incoming image is now the only one drawn. */
    if (b->incoming && now_ms - b->fade_t0 >= BS_BACKDROP_FADE_MS) {
        free(b->shown);
        b->shown = b->incoming;
        b->incoming = NULL;
    }
    /* A new target starts fading once its texture is on the GPU. */
    if (!b->incoming && b->wanted && wanted_ready && !same(b->wanted, b->shown)) {
        set_str(&b->incoming, b->wanted);
        b->fade_t0 = now_ms;
    }
    *out = (bs_backdrop_layers){.under = b->shown};
    if (b->incoming) {
        out->over = b->incoming;
        out->over_alpha = (float)bs_ease_out_cubic((now_ms - b->fade_t0) / BS_BACKDROP_FADE_MS);
    }
}

double bs_backdrop_animations_end(const bs_backdrop *b, double now_ms)
{
    if (!b->incoming)
        return -1;
    double end = b->fade_t0 + BS_BACKDROP_FADE_MS;
    /* The frame at the end swaps the layers; keep one coming until then. */
    return end > now_ms ? end : now_ms + 1;
}
