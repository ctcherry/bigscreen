/* The texture cache's pure rules; see texture_rules.h. */
#include "ui/texture_rules.h"

#include <math.h>

#include "ui/grid_layout.h"

void bs_fit_min_size(bs_fit_kind kind, int img_w, int img_h, int fb_w, int fb_h, int *min_w, int *min_h)
{
    *min_w = img_w;
    *min_h = img_h;
    if (img_w <= 0 || img_h <= 0 || fb_w <= 0 || fb_h <= 0)
        return;
    double sx = fb_w / (double)BS_CANVAS_W, sy = fb_h / (double)BS_CANVAS_H;
    double fit = sx < sy ? sx : sy; /* the canvas, letterboxed */
    double k;                       /* the image's scale as drawn, at most */
    if (kind == BS_FIT_BACKDROP) {
        /* Covers the whole window (full bleed). */
        double kx = fb_w / (double)img_w, ky = fb_h / (double)img_h;
        k = kx > ky ? kx : ky;
    } else if (kind == BS_FIT_LOGO) {
        /* Fitted inside its box. */
        double kx = BS_FIT_LOGO_W * fit / img_w, ky = BS_FIT_LOGO_H * fit / img_h;
        k = kx < ky ? kx : ky;
    } else {
        /* Covers the card. */
        bool poster = img_h > img_w;
        bool search = kind == BS_FIT_SEARCH_CARD;
        double bw = (poster ? (search ? BS_FIT_SEARCH_POSTER_W : BS_FIT_POSTER_W) : BS_FIT_LANDSCAPE_W) * fit;
        double bh = (poster ? (search ? BS_FIT_SEARCH_POSTER_H : BS_FIT_POSTER_H) : BS_FIT_LANDSCAPE_H) * fit;
        double kx = bw / img_w, ky = bh / img_h;
        k = kx > ky ? kx : ky;
    }
    k *= BS_FIT_MARGIN;
    if (k >= 1)
        return;
    int w = (int)ceil(img_w * k), h = (int)ceil(img_h * k);
    *min_w = w < 1 ? 1 : w;
    *min_h = h < 1 ? 1 : h;
}

int bs_fit_jpeg_scale(int w, int h, int min_w, int min_h)
{
    for (int m = 1; m < 8; m++)
        if ((long long)w * m / 8 >= min_w && (long long)h * m / 8 >= min_h)
            return m;
    return 8;
}

void bs_fit_decoded_size(bs_fit_kind kind, int img_w, int img_h, int fb_w, int fb_h, bool fit, int *w, int *h)
{
    *w = img_w;
    *h = img_h;
    if (!fit || img_w <= 0 || img_h <= 0)
        return;
    int min_w, min_h;
    bs_fit_min_size(kind, img_w, img_h, fb_w, fb_h, &min_w, &min_h);
    long long m = bs_fit_jpeg_scale(img_w, img_h, min_w, min_h);
    *w = (int)((img_w * m + 7) / 8);
    *h = (int)((img_h * m + 7) / 8);
}

bool bs_fit_needs_mips(bs_fit_kind kind, int stored_w) { return kind != BS_FIT_BACKDROP || stored_w <= BS_FIT_FALLBACK_W; }

size_t bs_fit_texture_bytes(int w, int h, bool mips)
{
    size_t total = 0;
    for (;;) {
        total += (size_t)w * (size_t)h * 4;
        if (!mips || (w == 1 && h == 1))
            return total;
        w = w / 2 > 0 ? w / 2 : 1;
        h = h / 2 > 0 ? h / 2 : 1;
    }
}

bool bs_fit_stale(uint64_t frame, uint64_t last_wanted, uint64_t keep_frames)
{
    return frame > last_wanted + keep_frames;
}

size_t bs_fit_scale_cap(size_t cap_1080p, int fb_w, int fb_h, double max_factor)
{
    double f = fb_w > 0 && fb_h > 0 ? (double)fb_w * fb_h / (BS_CANVAS_W * BS_CANVAS_H) : 1;
    f = f < 1 ? 1 : f > max_factor ? max_factor : f;
    return (size_t)((double)cap_1080p * f);
}

size_t bs_fit_over_cap(size_t total, size_t cap, const size_t *bytes, size_t n)
{
    size_t i = 0;
    for (; i < n && total > cap; i++)
        total -= bytes[i] < total ? bytes[i] : total;
    return i;
}

double bs_fit_median(const double *v, size_t n)
{
    double s[16];
    if (n == 0)
        return 0;
    if (n > 16)
        n = 16;
    for (size_t i = 0; i < n; i++) { /* insertion sort of a copy */
        size_t j = i;
        for (; j > 0 && s[j - 1] > v[i]; j--)
            s[j] = s[j - 1];
        s[j] = v[i];
    }
    return n % 2 ? s[n / 2] : (s[n / 2 - 1] + s[n / 2]) / 2;
}

bool bs_fit_pump_blocked(bool progressed, int fences_out) { return !progressed && fences_out == 0; }

bool bs_fit_may_make_storage(bool first_step, double spent_ms, double budget_ms, double make_ms)
{
    if (first_step)
        return spent_ms < budget_ms / 4;
    return spent_ms + make_ms < budget_ms;
}

bool bs_fit_too_small(bs_fit_kind kind, int stored_w, int stored_h, bool reduced, int have_w, int fb_w, int fb_h)
{
    if (!reduced)
        return false;
    int min_w, min_h;
    bs_fit_min_size(kind, stored_w, stored_h, fb_w, fb_h, &min_w, &min_h);
    return min_w > have_w;
}
