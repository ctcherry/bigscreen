/* BIGSCREEN_SCREENSHOT: writes the current back buffer as a PNG (dev aid). */
#include "ui/screenshot.h"

#include <epoxy/gl.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>

#include "core/util.h"
#include "osfile/osfile.h"

bool bs_screenshot_write(const char *path, int w, int h)
{
    unsigned char *px = bs_xmalloc((size_t)w * (size_t)h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    bs_osfile_replace r;
    if (bs_osfile_replace_begin(&r, path, 0666) != 0) {
        free(px);
        return false;
    }
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    bool ok = false;
    if (png && info && !setjmp(png_jmpbuf(png))) {
        png_init_io(png, r.file);
        png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                     PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
        png_write_info(png, info);
        for (int y = h - 1; y >= 0; y--) /* GL rows are bottom-up */
            png_write_row(png, px + (size_t)y * (size_t)w * 4);
        png_write_end(png, NULL);
        ok = true;
    }
    png_destroy_write_struct(&png, &info);
    if (ok)
        ok = bs_osfile_replace_commit(&r, false) == 0;
    else
        bs_osfile_replace_abort(&r);
    free(px);
    return ok;
}
