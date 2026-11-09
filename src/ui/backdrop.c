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

static bool same_image(const bs_backdrop_image *a, const char *handle, bool standin)
{
    return same(a->handle, handle) && (!handle || a->standin == standin);
}

void bs_backdrop_clear(bs_backdrop *b)
{
    free(b->wanted);
    free(b->standin);
    free(b->shown.handle);
    free(b->incoming.handle);
    *b = (bs_backdrop){0};
}

void bs_backdrop_reset(bs_backdrop *b)
{
    char *wanted = b->wanted, *standin = b->standin;
    b->wanted = b->standin = NULL;
    bs_backdrop_clear(b);
    b->wanted = wanted;
    b->standin = standin;
    b->wanted_new = true; /* the stand-in's wait starts again */
}

void bs_backdrop_set(bs_backdrop *b, const char *handle, const char *standin)
{
    if (!handle)
        return;
    if (!same(b->wanted, handle))
        b->wanted_new = true;
    set_str(&b->wanted, handle);
    set_str(&b->standin, standin);
}

void bs_backdrop_set_images(bs_backdrop *b, char *const images[BS_IMAGE_ROLE_COUNT])
{
    bs_backdrop_set(b, bs_backdrop_handle(images), images[BS_IMAGE_POSTER]);
}

void bs_backdrop_step(bs_backdrop *b, double now_ms, bool wanted_ready, bool standin_ready, bs_backdrop_layers *out)
{
    if (b->wanted_new) {
        b->wanted_new = false;
        b->wanted_t0 = now_ms;
    }
    /* A finished fade: the incoming image is now the only one drawn. */
    if (b->incoming.handle && now_ms - b->fade_t0 >= BS_BACKDROP_FADE_MS) {
        free(b->shown.handle);
        b->shown = b->incoming;
        b->incoming = (bs_backdrop_image){0};
    }
    /* The target: its backdrop once that's on the GPU, else (after the
     * wait) its stand-in, unless its backdrop is already showing. */
    const char *target = NULL;
    bool standin = false;
    b->standin_waiting = false;
    if (b->wanted && wanted_ready) {
        target = b->wanted;
    } else if (b->wanted && b->standin && !same_image(&b->shown, b->wanted, false) &&
               !same_image(&b->incoming, b->wanted, false)) {
        double due = b->wanted_t0 + BS_BACKDROP_STANDIN_DELAY_MS;
        if (now_ms < due)
            b->standin_waiting = true, b->standin_due = due;
        else if (standin_ready)
            target = b->standin, standin = true;
    }
    /* A new target starts fading once its texture is on the GPU. */
    if (!b->incoming.handle && target && !same_image(&b->shown, target, standin)) {
        set_str(&b->incoming.handle, target);
        b->incoming.standin = standin;
        b->fade_t0 = now_ms;
    }
    *out = (bs_backdrop_layers){.under = b->shown.handle, .under_standin = b->shown.standin};
    if (b->incoming.handle) {
        out->over = b->incoming.handle;
        out->over_standin = b->incoming.standin;
        out->over_alpha = (float)bs_ease_out_cubic((now_ms - b->fade_t0) / BS_BACKDROP_FADE_MS);
    }
}

double bs_backdrop_animations_end(const bs_backdrop *b, double now_ms)
{
    double end = -1;
    if (b->incoming.handle) {
        end = b->fade_t0 + BS_BACKDROP_FADE_MS;
        /* The frame at the end swaps the layers; keep one coming until then. */
        if (end <= now_ms)
            end = now_ms + 1;
    }
    if (b->standin_waiting && b->standin_due > end)
        end = b->standin_due > now_ms ? b->standin_due : now_ms + 1;
    return end;
}
