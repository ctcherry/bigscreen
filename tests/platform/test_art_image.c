/* The Artwork Pipeline's pure pixel work (resize, cover crop, blur, the
 * baked backdrop). No files, codecs or GL. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "platform/art_image.h"

static uint8_t *px(bs_image *img, int x, int y) { return img->px + ((size_t)y * img->w + x) * img->channels; }

static bs_image solid(int w, int h, int channels, uint8_t r, uint8_t g, uint8_t b)
{
    bs_image img = bs_image_new(w, h, channels);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = px(&img, x, y);
            p[0] = r, p[1] = g, p[2] = b;
            if (channels == 4)
                p[3] = 255;
        }
    return img;
}

static void test_fit_keeps_the_aspect_and_never_upscales(void)
{
    int w, h;
    bs_image_fit_size(2000, 3000, 480, 720, &w, &h);
    CHECK_INT(w, 480);
    CHECK_INT(h, 720);
    bs_image_fit_size(3840, 2160, 1920, 1080, &w, &h);
    CHECK_INT(w, 1920);
    CHECK_INT(h, 1080);
    bs_image_fit_size(1000, 1000, 800, 310, &w, &h); /* height-bound */
    CHECK_INT(w, 310);
    CHECK_INT(h, 310);
    bs_image_fit_size(400, 155, 800, 310, &w, &h); /* already small */
    CHECK_INT(w, 400);
    CHECK_INT(h, 155);
    bs_image_fit_size(10000, 1, 100, 100, &w, &h); /* never 0 */
    CHECK_INT(w, 100);
    CHECK_INT(h, 1);
}

static void test_resizing_a_flat_image_keeps_its_colour(void)
{
    bs_image src = solid(37, 53, 3, 200, 100, 50);
    int sizes[][2] = {{10, 14}, {37, 53}, {100, 150}, {1, 1}};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        bs_image out = bs_image_resize(&src, sizes[i][0], sizes[i][1]);
        CHECK_INT(out.w, sizes[i][0]);
        CHECK_INT(out.h, sizes[i][1]);
        CHECK_INT(out.channels, 3);
        bool flat = true;
        for (int y = 0; y < out.h; y++)
            for (int x = 0; x < out.w; x++) {
                uint8_t *p = px(&out, x, y);
                flat = flat && p[0] == 200 && p[1] == 100 && p[2] == 50;
            }
        CHECK(flat);
        bs_image_free(&out);
    }
    bs_image_free(&src);
}

/* Shrinking a fine checkerboard averages it to grey instead of aliasing
 * to black or white. */
static void test_downscaling_averages_detail(void)
{
    bs_image src = bs_image_new(64, 64, 3);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            uint8_t v = ((x + y) & 1) ? 255 : 0;
            uint8_t *p = px(&src, x, y);
            p[0] = p[1] = p[2] = v;
        }
    bs_image out = bs_image_resize(&src, 8, 8);
    bool grey = true;
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++)
            grey = grey && abs(px(&out, x, y)[0] - 128) <= 3;
    CHECK(grey);
    bs_image_free(&out);
    bs_image_free(&src);
}

/* Upscaling a two-pixel ramp is a smooth ramp, ends kept. */
static void test_upscaling_interpolates(void)
{
    bs_image src = bs_image_new(2, 1, 3);
    px(&src, 1, 0)[0] = 200;
    bs_image out = bs_image_resize(&src, 8, 1);
    CHECK_INT(px(&out, 0, 0)[0], 0);
    CHECK_INT(px(&out, 7, 0)[0], 200);
    bool rising = true;
    for (int x = 1; x < 8; x++)
        rising = rising && px(&out, x, 0)[0] >= px(&out, x - 1, 0)[0];
    CHECK(rising);
    CHECK(px(&out, 3, 0)[0] > 40 && px(&out, 4, 0)[0] < 160);
    bs_image_free(&out);
    bs_image_free(&src);
}

/* A white logo on transparent black (RGB 0 under alpha 0, the usual PNG):
 * a downscaled edge pixel is white at part alpha, not grey (PL-15), since
 * colour is weighted by alpha. Alpha itself is resampled like colour. */
static void test_alpha_is_resampled_and_weights_colour(void)
{
    bs_image src = solid(20, 20, 4, 255, 255, 255);
    for (int y = 0; y < 20; y++)
        for (int x = 0; x < 10; x++) {
            uint8_t *p = px(&src, x, y);
            p[0] = p[1] = p[2] = p[3] = 0;
        }
    bs_image out = bs_image_resize(&src, 4, 4);
    CHECK_INT(out.channels, 4);
    CHECK_INT(px(&out, 0, 0)[3], 0);
    CHECK_INT(px(&out, 3, 3)[3], 255);
    int edges = 0;
    for (int x = 0; x < 4; x++) {
        const uint8_t *p = px(&out, x, 2);
        if (p[3] > 0 && p[3] < 255) {
            edges++;
            CHECK_INT(p[0], 255);
            CHECK_INT(p[1], 255);
            CHECK_INT(p[2], 255);
        }
    }
    CHECK(edges > 0); /* the edge is there to see */
    bs_image_free(&out);
    /* Fully transparent everywhere: the colour is averaged as it was (a
     * JPEG made from it drops the alpha and shows that colour). */
    bs_image clear = solid(8, 8, 4, 40, 80, 120);
    for (int i = 0; i < 64; i++)
        clear.px[i * 4 + 3] = 0;
    out = bs_image_resize(&clear, 2, 2);
    CHECK_INT(px(&out, 1, 1)[0], 40);
    CHECK_INT(px(&out, 1, 1)[2], 120);
    CHECK_INT(px(&out, 1, 1)[3], 0);
    bs_image_free(&out);
    bs_image_free(&clear);
    bs_image_free(&src);
}

/* Cover crops the centre: a wide image's outer thirds are cut away. */
static void test_cover_crops_the_centre(void)
{
    bs_image src = bs_image_new(30, 10, 3);
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 30; x++)
            px(&src, x, y)[0] = (x >= 10 && x < 20) ? 255 : 0;
    bs_image out = bs_image_cover(&src, 5, 5);
    CHECK_INT(out.w, 5);
    CHECK_INT(out.h, 5);
    bool all_middle = true;
    for (int y = 0; y < 5; y++)
        for (int x = 0; x < 5; x++)
            all_middle = all_middle && px(&out, x, y)[0] > 240;
    CHECK(all_middle);
    bs_image_free(&out);
    bs_image_free(&src);
}

static void test_blur_spreads_a_point_and_keeps_flat_areas(void)
{
    bs_image img = bs_image_new(21, 21, 3);
    px(&img, 10, 10)[0] = 255;
    bs_image_blur(&img, 2);
    CHECK(px(&img, 10, 10)[0] < 255);
    CHECK(px(&img, 10, 10)[0] > px(&img, 13, 10)[0]);
    CHECK(px(&img, 12, 10)[0] > 0);
    CHECK_INT(px(&img, 0, 0)[0], 0);
    bs_image_free(&img);

    bs_image flat = solid(9, 9, 3, 90, 90, 90);
    bs_image_blur(&flat, 3);
    CHECK_INT(px(&flat, 0, 0)[0], 90);
    CHECK_INT(px(&flat, 4, 4)[0], 90);
    bs_image_free(&flat);
}

/* The backdrop is dimmed everywhere, and darkest toward the bottom left. */
static void test_the_baked_backdrop_darkens_toward_the_left_and_bottom(void)
{
    bs_image img = solid(192, 108, 3, 250, 250, 250);
    bs_image_bake_backdrop(&img, 0.6f);
    int top_right = px(&img, 191, 0)[0];
    int top_left = px(&img, 0, 0)[0];
    int bottom_right = px(&img, 191, 107)[0];
    int bottom_left = px(&img, 0, 107)[0];
    CHECK(top_right <= 150 + 1 && top_right >= 140);
    CHECK(top_left < top_right);
    CHECK(bottom_right < top_right);
    CHECK(bottom_left < top_left && bottom_left < bottom_right);
    CHECK(bottom_left < 60);
    bs_image_free(&img);

    CHECK(bs_backdrop_shade(0.6f, 1, 0) > 0.59f);
    CHECK(bs_backdrop_shade(0.6f, 0, 1) < bs_backdrop_shade(0.6f, 0.5f, 0.5f));
}

/* The landscape card's foot shade, as cards.c drew it: nothing at the top,
 * 72% black at the foot, each row by its centre; colour only. */
static void test_the_baked_foot_darkens_toward_the_bottom(void)
{
    bs_image img = solid(8, 100, 4, 200, 100, 50);
    bs_image_bake_foot(&img, 0.72f);
    CHECK_INT(px(&img, 3, 0)[0], 199); /* 200 * (1 - 0.72 * 0.005) */
    CHECK_INT(px(&img, 3, 50)[0], 127); /* 200 * (1 - 0.72 * 0.505) */
    CHECK_INT(px(&img, 3, 99)[0], 57);  /* 200 * (1 - 0.72 * 0.995) */
    CHECK_INT(px(&img, 3, 99)[1], 28);
    CHECK_INT(px(&img, 3, 99)[3], 255);
    CHECK_INT(px(&img, 0, 70)[2], px(&img, 7, 70)[2]); /* the same across a row */
    bs_image_free(&img);
}

static void test_gradient_runs_top_to_bottom(void)
{
    bs_image img = bs_image_new(3, 11, 3);
    const uint8_t top[3] = {0, 0, 0}, bottom[3] = {100, 200, 250};
    bs_image_fill_gradient(&img, top, bottom);
    CHECK_INT(px(&img, 0, 0)[2], 0);
    CHECK_INT(px(&img, 2, 10)[2], 250);
    CHECK(abs(px(&img, 1, 5)[1] - 100) <= 1);
    bs_image_free(&img);
}

static void test_mip_chain_matches_gl_sizes_and_averages(void)
{
    CHECK_INT(bs_image_mip_levels(480, 720), 10);
    CHECK_INT(bs_image_mip_levels(1, 1), 1);
    CHECK_INT(bs_image_mip_levels(5, 3), 3);
    /* 5x3, 2x1, 1x1 */
    CHECK_INT((int)bs_image_mip_offset(5, 3, 1), 60);
    CHECK_INT((int)bs_image_mip_offset(5, 3, 2), 68);
    CHECK_INT((int)bs_image_mip_offset(5, 3, 3), 72);
    bs_image img = solid(5, 3, 4, 0, 0, 0);
    for (int y = 0; y < 3; y++)
        for (int x = 0; x < 5; x++)
            px(&img, x, y)[0] = (uint8_t)(10 * x + 100 * y);
    px(&img, 1, 1)[3] = 0;
    CHECK_INT(bs_image_add_mips(&img), 3);
    const uint8_t *l1 = img.px + 60, *l2 = img.px + 68;
    CHECK_INT(l1[0], 37);  /* (0 + 10 + 100) / 3: rows 0-1, columns 0-1; the transparent 110 doesn't count */
    CHECK_INT(l1[4], 75);  /* columns 2-3; column 4 and row 2 are left out */
    CHECK_INT(l1[3], 191); /* one transparent pixel of four: (3 * 255 + 2) / 4 */
    CHECK_INT(l2[0], 59);  /* the 1x1 averages the 2x1: (37 * 191 + 75 * 255) / (191 + 255) */
    CHECK_INT(l1[7], 255);
    bs_image_free(&img);
    /* A flat colour stays flat all the way down. */
    bs_image flat = solid(37, 53, 4, 200, 100, 50);
    int levels = bs_image_add_mips(&flat);
    const uint8_t *last = flat.px + bs_image_mip_offset(37, 53, levels - 1);
    CHECK_INT(last[0], 200);
    CHECK_INT(last[1], 100);
    CHECK_INT(last[2], 50);
    CHECK_INT(last[3], 255);
    bs_image_free(&flat);
    /* PL-15: white on transparent black stays white at the edge. */
    bs_image logo = solid(2, 2, 4, 255, 255, 255);
    memset(px(&logo, 0, 0), 0, 4);
    memset(px(&logo, 0, 1), 0, 4);
    CHECK_INT(bs_image_add_mips(&logo), 2);
    const uint8_t *edge = logo.px + 16;
    CHECK_INT(edge[0], 255);
    CHECK_INT(edge[3], 128); /* (2 * 255 + 2) / 4 */
    bs_image_free(&logo);
}

int main(void)
{
    RUN(test_fit_keeps_the_aspect_and_never_upscales);
    RUN(test_resizing_a_flat_image_keeps_its_colour);
    RUN(test_downscaling_averages_detail);
    RUN(test_upscaling_interpolates);
    RUN(test_alpha_is_resampled_and_weights_colour);
    RUN(test_cover_crops_the_centre);
    RUN(test_blur_spreads_a_point_and_keeps_flat_areas);
    RUN(test_the_baked_backdrop_darkens_toward_the_left_and_bottom);
    RUN(test_the_baked_foot_darkens_toward_the_bottom);
    RUN(test_gradient_runs_top_to_bottom);
    RUN(test_mip_chain_matches_gl_sizes_and_averages);
    return test_report();
}
