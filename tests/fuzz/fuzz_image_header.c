/* libFuzzer: the image checks in art_codec.c on any bytes: the header peek
 * (bs_image_peek_size) and the sniff-and-decode (JPEG, PNG, WebP) the
 * Artwork Pipeline runs on every download and the texture loader on every
 * cached variant. The input's length picks the decode: full size, scaled
 * for a poster box, or as the texture loader asks (RGBA, sized by a fit). */
#include "fuzz.h"

#include "platform/art_codec.h"

static void fit_poster(void *ctx, int w, int h, int *min_w, int *min_h)
{
    (void)ctx;
    *min_w = w > 480 ? 240 : 0;
    *min_h = h > 720 ? 360 : 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    int w = 0, h = 0;
    if (bs_image_peek_size(data, size, &w, &h) && (w <= 0 || h <= 0))
        abort();
    bs_image img = {0};
    char *error = NULL;
    bool ok;
    switch (size % 3) {
    case 0:
        ok = bs_image_decode(data, size, 0, 0, &img, &error);
        break;
    case 1:
        ok = bs_image_decode(data, size, 240, 360, &img, &error);
        break;
    default: {
        bs_image_want want = {.fit = fit_poster, .rgba = true};
        ok = bs_image_decode_as(data, size, &want, &img, &error);
        break;
    }
    }
    if (ok && (!img.px || img.w <= 0 || img.h <= 0 || error))
        abort();
    if (!ok && (!error || img.px))
        abort();
    bs_image_free(&img);
    free(error);
    return 0;
}
