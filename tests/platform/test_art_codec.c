/* Decoding the images a Catalog Source sends (art_codec.h; PL-6, PL-22):
 * a header claiming a huge image is refused before anything that size is
 * allocated, truncated and corrupt files of each kind fail cleanly, a CMYK
 * JPEG is converted, and a JPEG is scaled while decoding to the smallest
 * 1/8 step that still covers min_w x min_h. The images are made here
 * (libjpeg, libpng's simplified API through art_codec, libwebp's
 * encoder), some with their headers patched afterwards. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>
#include <webp/encode.h>

#include "../test.h"
#include "platform/art_codec.h"

/* ---- Making images ------------------------------------------------------------ */

static bs_image pattern(int w, int h, int channels)
{
    bs_image img = bs_image_new(w, h, channels);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *p = img.px + ((size_t)y * w + x) * channels;
            p[0] = (uint8_t)(x * 255 / (w > 1 ? w - 1 : 1));
            p[1] = (uint8_t)(y * 255 / (h > 1 ? h - 1 : 1));
            p[2] = 90;
            if (channels == 4)
                p[3] = 255;
        }
    return img;
}

static unsigned char *jpeg_of(int w, int h, size_t *len)
{
    bs_image img = pattern(w, h, 3);
    unsigned char *data = NULL;
    char *error = NULL;
    CHECK(bs_image_encode_jpeg(&img, 85, &data, len, &error));
    free(error);
    bs_image_free(&img);
    return data;
}

static unsigned char *png_of(int w, int h, int channels, size_t *len)
{
    bs_image img = pattern(w, h, channels);
    unsigned char *data = NULL;
    char *error = NULL;
    CHECK(bs_image_encode_png(&img, &data, len, &error));
    free(error);
    bs_image_free(&img);
    return data;
}

/* Lossless, so the decoded pixels can be compared. */
static unsigned char *webp_of(int w, int h, size_t *len)
{
    bs_image img = pattern(w, h, 3);
    uint8_t *out = NULL;
    *len = WebPEncodeLosslessRGB(img.px, w, h, w * 3, &out);
    CHECK(*len > 0);
    unsigned char *data = malloc(*len);
    memcpy(data, out, *len);
    WebPFree(out);
    bs_image_free(&img);
    return data;
}

/* A CMYK JPEG, every pixel `cmyk` as stored. libjpeg writes an Adobe
 * marker for CMYK, and by that marker's convention (Photoshop's) the
 * stored values are inverted: 255 is no ink. */
static unsigned char *cmyk_jpeg_of(int w, int h, const uint8_t cmyk[4], size_t *len)
{
    struct jpeg_compress_struct cinfo;
    struct jpeg_error_mgr jerr;
    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);
    unsigned char *mem = NULL;
    unsigned long mem_len = 0;
    jpeg_mem_dest(&cinfo, &mem, &mem_len);
    cinfo.image_width = (JDIMENSION)w;
    cinfo.image_height = (JDIMENSION)h;
    cinfo.input_components = 4;
    cinfo.in_color_space = JCS_CMYK;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, 95, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    uint8_t *row = malloc((size_t)w * 4);
    for (int x = 0; x < w; x++)
        memcpy(row + (size_t)x * 4, cmyk, 4);
    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW r = row;
        jpeg_write_scanlines(&cinfo, &r, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    free(row);
    *len = mem_len;
    return mem;
}

/* ---- Patching headers ------------------------------------------------------------ */

static void put_be16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8), p[1] = (unsigned char)v; }
static void put_be32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)(v >> 24), p[1] = (unsigned char)(v >> 16), p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

/* The JPEG's start-of-frame now says w x h. */
static void patch_jpeg_size(unsigned char *data, size_t len, unsigned w, unsigned h)
{
    for (size_t i = 2; i + 9 < len; i++) {
        if (data[i] == 0xFF && data[i + 1] == 0xC0) {
            put_be16(data + i + 5, h);
            put_be16(data + i + 7, w);
            return;
        }
    }
    CHECK(!"no SOF0 marker");
}

static unsigned crc32_of(const unsigned char *p, size_t n)
{
    unsigned c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return c ^ 0xFFFFFFFFu;
}

/* The PNG's IHDR now says w x h (its CRC made good again, so libpng
 * reads it as a real header). */
static void patch_png_size(unsigned char *data, unsigned w, unsigned h)
{
    put_be32(data + 16, w);
    put_be32(data + 20, h);
    put_be32(data + 29, crc32_of(data + 12, 17));
}

/* A lossless WebP's VP8L header now says w x h (at most 16384 a side,
 * all VP8L can say). */
static void patch_webp_size(unsigned char *data, size_t len, unsigned w, unsigned h)
{
    CHECK(len > 25 && memcmp(data + 12, "VP8L", 4) == 0 && data[20] == 0x2f);
    uint32_t bits = (uint32_t)data[21] | (uint32_t)data[22] << 8 | (uint32_t)data[23] << 16 | (uint32_t)data[24] << 24;
    bits &= ~0x0FFFFFFFu;
    bits |= (w - 1) & 0x3FFF;
    bits |= ((h - 1) & 0x3FFF) << 14;
    for (int i = 0; i < 4; i++)
        data[21 + i] = (unsigned char)(bits >> (8 * i));
}

/* ---- Decoding ------------------------------------------------------------------- */

/* Decodes; true if it did. A failure must say why, and leave no image. */
static bool decodes(const unsigned char *data, size_t len, int min_w, int min_h, bs_image *out)
{
    char *error = NULL;
    bool ok = bs_image_decode(data, len, min_w, min_h, out, &error);
    if (!ok) {
        CHECK(error != NULL && error[0] != '\0');
        CHECK(out->px == NULL);
    }
    free(error);
    return ok;
}

static bool refused_with(const unsigned char *data, size_t len, const char *phrase)
{
    bs_image img;
    char *error = NULL;
    bool ok = bs_image_decode(data, len, 0, 0, &img, &error);
    bool said = !ok && error && strstr(error, phrase);
    if (!said)
        fprintf(stderr, "  decode said: %s\n", ok ? "(decoded)" : error ? error : "(no error)");
    if (ok)
        bs_image_free(&img);
    free(error);
    return said;
}

static void test_the_images_made_here_decode(void)
{
    size_t len;
    bs_image img;
    unsigned char *jpg = jpeg_of(64, 40, &len);
    CHECK(decodes(jpg, len, 0, 0, &img));
    CHECK_INT(img.w, 64);
    CHECK_INT(img.h, 40);
    CHECK_INT(img.channels, 3);
    bs_image_free(&img);
    free(jpg);
    unsigned char *png = png_of(64, 40, 4, &len);
    CHECK(decodes(png, len, 0, 0, &img));
    CHECK_INT(img.channels, 4);
    bs_image_free(&img);
    free(png);
    unsigned char *webp = webp_of(64, 40, &len);
    CHECK(decodes(webp, len, 0, 0, &img));
    CHECK_INT(img.w, 64);
    CHECK_INT(img.h, 40);
    CHECK_INT(img.px[((size_t)39 * 64 + 63) * img.channels], 255); /* lossless */
    bs_image_free(&img);
    free(webp);
}

/* A few hundred bytes claiming more than 16,384 a side or 64 megapixels
 * fail like any other bad image, before the pixels are allocated (the
 * allocation would abort, or fill memory). Each would ask for gigabytes:
 * run under a small address-space limit, the old code aborts here. */
static void test_a_header_claiming_a_huge_image_is_refused(void)
{
    size_t len;
    unsigned char *jpg = jpeg_of(32, 32, &len);
    patch_jpeg_size(jpg, len, 20000, 30000); /* too wide */
    CHECK(refused_with(jpg, len, "too large"));
    patch_jpeg_size(jpg, len, 65000, 65000); /* under libjpeg's own 65,500 */
    CHECK(refused_with(jpg, len, "too large"));
    patch_jpeg_size(jpg, len, 16000, 16000); /* each side allowed; 256 megapixels */
    CHECK(refused_with(jpg, len, "too large"));
    free(jpg);

    unsigned char *png = png_of(32, 32, 4, &len);
    patch_png_size(png, 100000, 20); /* too wide (libpng's own limit is 1,000,000) */
    CHECK(refused_with(png, len, "too large"));
    patch_png_size(png, 16000, 16000);
    CHECK(refused_with(png, len, "too large"));
    free(png);

    unsigned char *webp = webp_of(32, 32, &len);
    patch_webp_size(webp, len, 16384, 16384); /* 268 megapixels */
    CHECK(refused_with(webp, len, "too large"));
    free(webp);
}

/* The limits themselves: 16,384 a side is allowed (its refusal, if any, is
 * the truncated data's, not the size's). */
static void test_the_size_limit_is_inclusive(void)
{
    size_t len;
    unsigned char *png = png_of(32, 32, 3, &len);
    patch_png_size(png, 16384, 16);
    bs_image img;
    char *error = NULL;
    bool ok = bs_image_decode(png, len, 0, 0, &img, &error);
    CHECK(!ok); /* the data is for 32 x 32 */
    CHECK(error && !strstr(error, "too large"));
    free(error);
    free(png);
}

static void test_truncated_files_fail(void)
{
    size_t len;
    bs_image img;
    unsigned char *jpg = jpeg_of(200, 120, &len);
    CHECK(!decodes(jpg, len / 2, 0, 0, &img)); /* libjpeg would fill the rest with grey */
    CHECK(!decodes(jpg, 10, 0, 0, &img));
    CHECK(!decodes(jpg, 3, 0, 0, &img));
    free(jpg);
    unsigned char *png = png_of(200, 120, 4, &len);
    CHECK(!decodes(png, len / 2, 0, 0, &img));
    CHECK(!decodes(png, 20, 0, 0, &img));
    free(png);
    unsigned char *webp = webp_of(200, 120, &len);
    CHECK(!decodes(webp, len / 2, 0, 0, &img));
    CHECK(!decodes(webp, 16, 0, 0, &img));
    free(webp);
}

/* The signature kept, what follows it garbage. */
static void scramble(unsigned char *data, size_t from, size_t len)
{
    unsigned s = 7;
    for (size_t i = from; i < len; i++) {
        s = s * 1103515245u + 12345u;
        data[i] = (unsigned char)(s >> 16);
    }
}

static void test_corrupt_files_fail(void)
{
    size_t len;
    bs_image img;
    unsigned char *jpg = jpeg_of(64, 64, &len);
    scramble(jpg, 3, len);
    CHECK(!decodes(jpg, len, 0, 0, &img));
    free(jpg);
    unsigned char *png = png_of(64, 64, 3, &len);
    scramble(png, 8, len);
    CHECK(!decodes(png, len, 0, 0, &img));
    free(png);
    unsigned char *webp = webp_of(64, 64, &len);
    scramble(webp, 12, len);
    CHECK(!decodes(webp, len, 0, 0, &img));
    free(webp);
    const unsigned char gif[] = "GIF89a\x01\x00\x01\x00\x00\x00\x00";
    char *error = NULL;
    CHECK(!bs_image_decode(gif, sizeof gif, 0, 0, &img, &error));
    CHECK_STR(error, "not a JPEG, PNG or WebP image");
    free(error);
}

/* A CMYK JPEG (libjpeg makes RGB only from YCbCr and grey) comes out as
 * RGB, for the pipeline and (as RGBA) for the texture loader. */
static void test_a_cmyk_jpeg_is_converted(void)
{
    size_t len;
    const uint8_t cyan[4] = {0, 255, 255, 255}; /* inverted: full cyan, no other ink */
    unsigned char *jpg = cmyk_jpeg_of(16, 8, cyan, &len);
    bs_image img;
    CHECK(decodes(jpg, len, 0, 0, &img));
    if (img.px) {
        CHECK_INT(img.channels, 3);
        CHECK_INT(img.w, 16);
        CHECK(img.px[0] <= 8 && img.px[1] >= 247 && img.px[2] >= 247);
    }
    bs_image_free(&img);
    char *error = NULL;
    bs_image_want want = {.rgba = true};
    CHECK(bs_image_decode_as(jpg, len, &want, &img, &error));
    if (img.px) {
        CHECK_INT(img.channels, 4);
        CHECK(img.px[0] <= 8 && img.px[1] >= 247 && img.px[3] == 255);
    }
    bs_image_free(&img);
    free(error);
    free(jpg);
    const uint8_t black[4] = {255, 255, 255, 0}; /* only K, full */
    jpg = cmyk_jpeg_of(16, 8, black, &len);
    CHECK(decodes(jpg, len, 0, 0, &img));
    if (img.px)
        CHECK(img.px[0] <= 8 && img.px[1] <= 8 && img.px[2] <= 8);
    bs_image_free(&img);
    free(jpg);
}

/* PL-22: the smallest M/8 scale whose size still covers min_w x min_h. */
static void test_a_jpeg_is_scaled_to_the_smallest_step_that_covers_the_minimum(void)
{
    size_t len;
    unsigned char *jpg = jpeg_of(2000, 3000, &len);
    struct {
        int min_w, min_h, w, h;
    } cases[] = {
        {0, 0, 2000, 3000},      /* no minimum: full size */
        {480, 720, 500, 750},    /* 2/8: 1/8 (250 x 375) is too small */
        {250, 375, 250, 375},    /* exactly 1/8 */
        {1001, 1, 1250, 1875},   /* 5/8: 4/8 is 1000 wide */
        {1, 2251, 1750, 2625},   /* 7/8: 6/8 is 2250 high */
        {2000, 3000, 2000, 3000}, /* only full size covers it */
        {4000, 6000, 2000, 3000}, /* never upscaled */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        bs_image img;
        CHECK(decodes(jpg, len, cases[i].min_w, cases[i].min_h, &img));
        CHECK_INT(img.w, cases[i].w);
        CHECK_INT(img.h, cases[i].h);
        bs_image_free(&img);
    }
    /* PNG and WebP come out full size whatever the minimum. */
    unsigned char *png = png_of(300, 200, 3, &len);
    bs_image img;
    CHECK(decodes(png, len, 30, 20, &img));
    CHECK_INT(img.w, 300);
    bs_image_free(&img);
    free(png);
    free(jpg);
}

int main(void)
{
    RUN(test_the_images_made_here_decode);
    RUN(test_a_header_claiming_a_huge_image_is_refused);
    RUN(test_the_size_limit_is_inclusive);
    RUN(test_truncated_files_fail);
    RUN(test_corrupt_files_fail);
    RUN(test_a_cmyk_jpeg_is_converted);
    RUN(test_a_jpeg_is_scaled_to_the_smallest_step_that_covers_the_minimum);
    return test_report();
}
