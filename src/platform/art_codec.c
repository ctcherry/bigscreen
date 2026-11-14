/* JPEG/WebP/PNG decoding and JPEG/PNG writing; see art_codec.h. */
#include "platform/art_codec.h"

#include <errno.h>
#include <png.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>
#include <webp/decode.h>

#include "core/util.h"
#include "osfile/osfile.h"

/* The most pixels a header may claim (8192x8192). Every real poster,
 * backdrop and logo is far below it; above it, a few bytes of a damaged
 * or hostile file would have the decoder allocate gigabytes before it
 * finds the data cut short (fuzz finding, code-review ticket 63). */
#define MAX_PIXELS (8192ull * 8192ull)

static bool too_large(unsigned long long w, unsigned long long h, const char *format, char **error)
{
    if (w * h <= MAX_PIXELS)
        return false;
    *error = bs_xasprintf("%s: too large (%llux%llu)", format, w, h);
    return true;
}

/* ---- JPEG ------------------------------------------------------------------- */

typedef struct jpeg_err {
    struct jpeg_error_mgr mgr;
    jmp_buf jump;
    char message[JMSG_LENGTH_MAX];
    uint8_t *owned; /* freed on a longjmp (kept here, not in a local, so setjmp can't clobber it) */
    unsigned char *mem; /* jpeg_mem_dest's buffer (libjpeg mallocs it; freed on a longjmp) */
    unsigned long mem_len;
} jpeg_err;

static void jpeg_fail(j_common_ptr cinfo)
{
    jpeg_err *e = (jpeg_err *)cinfo->err;
    e->mgr.format_message(cinfo, e->message);
    longjmp(e->jump, 1);
}

static void jpeg_quiet(j_common_ptr cinfo, int level) { (void)cinfo, (void)level; }

static bool decode_jpeg(const unsigned char *data, size_t len, int min_w, int min_h, const bs_image_want *want,
                        bs_image *out, char **error)
{
    struct jpeg_decompress_struct cinfo;
    jpeg_err err;
    cinfo.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = jpeg_fail;
    err.mgr.emit_message = jpeg_quiet;
    err.owned = NULL;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&cinfo);
        free(err.owned);
        *error = bs_xasprintf("JPEG: %s", err.message);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, (unsigned long)len);
    jpeg_read_header(&cinfo, TRUE);
    if (too_large(cinfo.image_width, cinfo.image_height, "JPEG", error)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    bool rgba = want && want->rgba;
    cinfo.out_color_space = rgba ? JCS_EXT_RGBA : JCS_RGB;
    if (want && want->fit)
        want->fit(want->ctx, (int)cinfo.image_width, (int)cinfo.image_height, &min_w, &min_h);
    /* The smallest M/8 scale that still covers min_w x min_h. */
    cinfo.scale_denom = 8;
    cinfo.scale_num = 8;
    if (min_w > 0 && min_h > 0) {
        for (unsigned m = 1; m <= 8; m++) {
            if ((long long)cinfo.image_width * m / 8 >= min_w && (long long)cinfo.image_height * m / 8 >= min_h) {
                cinfo.scale_num = m;
                break;
            }
        }
    }
    cinfo.dct_method = JDCT_ISLOW;
    jpeg_start_decompress(&cinfo);
    int c = rgba ? 4 : 3;
    bs_image img = bs_image_new((int)cinfo.output_width, (int)cinfo.output_height, c);
    err.owned = img.px;
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = img.px + (size_t)cinfo.output_scanline * img.w * c;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    *out = img;
    return true;
}

/* ---- PNG ---------------------------------------------------------------------- */

static bool decode_png(const unsigned char *data, size_t len, bs_image *out, char **error)
{
    png_image png = {.version = PNG_IMAGE_VERSION};
    if (!png_image_begin_read_from_memory(&png, data, len)) {
        *error = bs_xasprintf("PNG: %s", png.message);
        return false;
    }
    if (too_large(png.width, png.height, "PNG", error)) {
        png_image_free(&png);
        return false;
    }
    bool alpha = (png.format & PNG_FORMAT_FLAG_ALPHA) != 0;
    png.format = alpha ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB;
    bs_image img = bs_image_new((int)png.width, (int)png.height, alpha ? 4 : 3);
    if (!png_image_finish_read(&png, NULL, img.px, 0, NULL)) {
        *error = bs_xasprintf("PNG: %s", png.message);
        png_image_free(&png);
        bs_image_free(&img);
        return false;
    }
    *out = img;
    return true;
}

/* ---- WebP --------------------------------------------------------------------- */

static bool decode_webp(const unsigned char *data, size_t len, bs_image *out, char **error)
{
    WebPBitstreamFeatures f;
    if (WebPGetFeatures(data, len, &f) != VP8_STATUS_OK || f.width <= 0 || f.height <= 0) {
        *error = bs_xstrdup("WebP: not a readable image");
        return false;
    }
    if (too_large((unsigned long long)f.width, (unsigned long long)f.height, "WebP", error))
        return false;
    int c = f.has_alpha ? 4 : 3;
    bs_image img = bs_image_new(f.width, f.height, c);
    size_t stride = (size_t)f.width * c, size = stride * f.height;
    uint8_t *ok = c == 4 ? WebPDecodeRGBAInto(data, len, img.px, size, (int)stride)
                         : WebPDecodeRGBInto(data, len, img.px, size, (int)stride);
    if (!ok) {
        bs_image_free(&img);
        *error = bs_xstrdup("WebP: decoding failed");
        return false;
    }
    *out = img;
    return true;
}

static bool decode(const unsigned char *data, size_t len, int min_w, int min_h, const bs_image_want *want, bs_image *out,
                   char **error)
{
    *out = (bs_image){0};
    *error = NULL;
    if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF)
        return decode_jpeg(data, len, min_w, min_h, want, out, error);
    if (len >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0)
        return decode_png(data, len, out, error);
    if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0)
        return decode_webp(data, len, out, error);
    *error = bs_xstrdup("not a JPEG, PNG or WebP image");
    return false;
}

bool bs_image_decode(const unsigned char *data, size_t len, int min_w, int min_h, bs_image *out, char **error)
{
    return decode(data, len, min_w, min_h, NULL, out, error);
}

bool bs_image_decode_as(const unsigned char *data, size_t len, const bs_image_want *want, bs_image *out, char **error)
{
    uint64_t *ns = want ? want->ns : NULL;
    uint64_t t0 = ns ? bs_art_io_now() : 0;
    bool ok = decode(data, len, 0, 0, want, out, error);
    if (ns)
        ns[BS_ART_IO_DECODE] += bs_art_io_now() - t0;
    return ok;
}

static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }

bool bs_image_peek_size(const unsigned char *data, size_t len, int *w, int *h)
{
    *w = *h = 0;
    if (len >= 24 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0 && memcmp(data + 12, "IHDR", 4) == 0) {
        *w = (int)be32(data + 16);
        *h = (int)be32(data + 20);
        return *w > 0 && *h > 0;
    }
    if (len < 4 || data[0] != 0xFF || data[1] != 0xD8)
        return false;
    /* JPEG: walk the markers to the first start-of-frame. */
    size_t i = 2;
    while (i + 4 <= len) {
        if (data[i] != 0xFF) {
            i++;
            continue;
        }
        unsigned m = data[i + 1];
        if (m == 0xFF || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { /* fill, TEM, RSTn: no length */
            i++;
            continue;
        }
        size_t seg = (size_t)data[i + 2] << 8 | data[i + 3];
        bool sof = m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC;
        if (sof && i + 9 <= len) {
            *h = (int)((unsigned)data[i + 5] << 8 | data[i + 6]);
            *w = (int)((unsigned)data[i + 7] << 8 | data[i + 8]);
            return *w > 0 && *h > 0;
        }
        if (m == 0xDA || seg < 2) /* start of scan before any frame: give up */
            return false;
        i += 2 + seg;
    }
    return false;
}

static bool load(const char *path, int min_w, int min_h, const bs_image_want *want, bs_image *out, char **error)
{
    *out = (bs_image){0};
    /* Ticket 37: each step timed when asked (want->ns), with no other change. */
    uint64_t *ns = want ? want->ns : NULL;
    uint64_t t0 = ns ? bs_art_io_now() : 0;
    FILE *f = bs_osfile_open_read(path);
    uint64_t t1 = ns ? bs_art_io_now() : 0;
    if (ns)
        ns[BS_ART_IO_OPEN] += t1 - t0;
    if (!f) {
        *error = bs_xstrdup(strerror(errno));
        return false;
    }
    unsigned char *data = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        if (len == cap) {
            cap = cap ? cap * 2 : 256 * 1024;
            data = bs_xrealloc(data, cap);
        }
        size_t n = fread(data + len, 1, cap - len, f);
        len += n;
        if (n == 0)
            break;
    }
    bool read_ok = !ferror(f);
    uint64_t t2 = ns ? bs_art_io_now() : 0;
    fclose(f);
    uint64_t t3 = ns ? bs_art_io_now() : 0;
    bool ok = read_ok && decode(data, len, min_w, min_h, want, out, error);
    if (ns) {
        ns[BS_ART_IO_READ] += t2 - t1;
        ns[BS_ART_IO_CLOSE] += t3 - t2;
        ns[BS_ART_IO_DECODE] += bs_art_io_now() - t3;
    }
    if (!read_ok)
        *error = bs_xstrdup("read error");
    free(data);
    return ok;
}

bool bs_image_load(const char *path, int min_w, int min_h, bs_image *out, char **error)
{
    return load(path, min_w, min_h, NULL, out, error);
}

bool bs_image_load_as(const char *path, const bs_image_want *want, bs_image *out, char **error)
{
    return load(path, 0, 0, want, out, error);
}

/* ---- Encoding and writing ---------------------------------------------------- */

bool bs_image_encode_jpeg(const bs_image *img, int quality, unsigned char **data, size_t *len, char **error)
{
    *data = NULL;
    *len = 0;
    *error = NULL;
    struct jpeg_compress_struct cinfo;
    jpeg_err err;
    cinfo.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = jpeg_fail;
    err.mgr.emit_message = jpeg_quiet;
    err.owned = NULL;
    err.mem = NULL;
    err.mem_len = 0;
    if (setjmp(err.jump)) {
        jpeg_destroy_compress(&cinfo);
        free(err.owned);
        free(err.mem);
        *error = bs_xasprintf("JPEG: %s", err.message);
        return false;
    }
    jpeg_create_compress(&cinfo);
    jpeg_mem_dest(&cinfo, &err.mem, &err.mem_len);
    cinfo.image_width = (JDIMENSION)img->w;
    cinfo.image_height = (JDIMENSION)img->h;
    cinfo.input_components = 3;
    cinfo.in_color_space = JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    jpeg_start_compress(&cinfo, TRUE);
    uint8_t *rgb = err.owned = bs_xmalloc((size_t)img->w * 3);
    while (cinfo.next_scanline < cinfo.image_height) {
        const uint8_t *src = img->px + (size_t)cinfo.next_scanline * img->w * img->channels;
        for (int x = 0; x < img->w; x++)
            memcpy(rgb + (size_t)x * 3, src + (size_t)x * img->channels, 3);
        JSAMPROW row = rgb;
        jpeg_write_scanlines(&cinfo, &row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    free(rgb);
    *data = err.mem;
    *len = err.mem_len;
    return true;
}

bool bs_image_encode_png(const bs_image *img, unsigned char **data, size_t *len, char **error)
{
    *data = NULL;
    *len = 0;
    *error = NULL;
    png_image png = {
        .version = PNG_IMAGE_VERSION,
        .width = (png_uint_32)img->w,
        .height = (png_uint_32)img->h,
        .format = img->channels == 4 ? PNG_FORMAT_RGBA : PNG_FORMAT_RGB,
    };
    /* Once for the size, once into a buffer of it. */
    png_alloc_size_t size = 0;
    bool ok = png_image_write_to_memory(&png, NULL, &size, 0, img->px, 0, NULL) && size > 0;
    unsigned char *buf = NULL;
    if (ok) {
        buf = bs_xmalloc(size);
        ok = png_image_write_to_memory(&png, buf, &size, 0, img->px, 0, NULL);
    }
    if (!ok) {
        *error = bs_xasprintf("PNG: %s", png.message[0] ? png.message : "can't encode");
        free(buf);
        png_image_free(&png);
        return false;
    }
    png_image_free(&png);
    *data = buf;
    *len = size;
    return true;
}

bool bs_image_write_bytes(const char *path, const unsigned char *data, size_t len, char **error)
{
    *error = NULL;
    /* Through osfile's replace, so a reader (the texture loader) never sees
     * half a file. Not synced: a variant lost to a crash is simply made
     * again. */
    bs_osfile_replace r;
    int err = bs_osfile_replace_begin(&r, path, 0666);
    if (err) {
        *error = bs_xstrdup(strerror(err));
        return false;
    }
    if (len && fwrite(data, 1, len, r.file) != len) {
        err = errno ? errno : EIO;
        bs_osfile_replace_abort(&r);
        *error = bs_xstrdup(strerror(err));
        return false;
    }
    err = bs_osfile_replace_commit(&r, false);
    if (err)
        *error = bs_xstrdup(strerror(err));
    return !err;
}

bool bs_image_write_jpeg(const char *path, const bs_image *img, int quality, char **error)
{
    unsigned char *data;
    size_t len;
    bool ok = bs_image_encode_jpeg(img, quality, &data, &len, error) && bs_image_write_bytes(path, data, len, error);
    free(data);
    return ok;
}

bool bs_image_write_png(const char *path, const bs_image *img, char **error)
{
    unsigned char *data;
    size_t len;
    bool ok = bs_image_encode_png(img, &data, &len, error) && bs_image_write_bytes(path, data, len, error);
    free(data);
    return ok;
}
