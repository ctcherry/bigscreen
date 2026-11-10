/* The generated title card; see art_titlecard.h. */
#include "platform/art_titlecard.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/platform.h"

#define MAX_LINES 5

static struct {
    pthread_mutex_t lock;
    FT_Library lib;
    FT_Face face;
    char *path;
    bool failed;
} T = {.lock = PTHREAD_MUTEX_INITIALIZER};

static bool load_face(const char *font_path)
{
    if (T.face && T.path && strcmp(T.path, font_path) == 0)
        return true;
    if (T.failed)
        return false;
    if (!T.lib && FT_Init_FreeType(&T.lib) != 0) {
        T.failed = true;
        return false;
    }
    if (FT_New_Face(T.lib, font_path, 0, &T.face) != 0) {
        char *shown = bs_path_display(bs_posix_fs()->path_style, font_path);
        BS_LOG_W("artwork", "title cards: can't load the font %s; they'll be plain", shown);
        free(shown);
        T.failed = true;
        return false;
    }
    T.path = bs_xstrdup(font_path);
    return true;
}

/* Decodes one UTF-8 code point and advances *s. */
static unsigned next_cp(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    unsigned cp = p[0];
    int n = cp < 0x80 ? 1 : (cp >> 5) == 6 ? 2 : (cp >> 4) == 14 ? 3 : (cp >> 3) == 30 ? 4 : 1;
    if (n > 1) {
        cp &= 0xFFu >> (n + 1);
        for (int i = 1; i < n; i++) {
            if ((p[i] & 0xC0) != 0x80) {
                n = 1;
                cp = 0xFFFD;
                break;
            }
            cp = (cp << 6) | (p[i] & 0x3F);
        }
    }
    *s += n;
    return cp;
}

static int text_width(const char *s, size_t len)
{
    int w = 0;
    const char *end = s + len;
    while (s < end && *s) {
        unsigned cp = next_cp(&s);
        if (FT_Load_Char(T.face, cp, FT_LOAD_DEFAULT) == 0)
            w += (int)(T.face->glyph->advance.x >> 6);
    }
    return w;
}

static void draw_text(bs_image *img, const char *s, size_t len, int x, int baseline, const uint8_t rgb[3],
                      float opacity)
{
    const char *end = s + len;
    while (s < end && *s) {
        unsigned cp = next_cp(&s);
        if (FT_Load_Char(T.face, cp, FT_LOAD_RENDER) != 0)
            continue;
        FT_GlyphSlot g = T.face->glyph;
        for (unsigned row = 0; row < g->bitmap.rows; row++) {
            int y = baseline - g->bitmap_top + (int)row;
            if (y < 0 || y >= img->h)
                continue;
            for (unsigned col = 0; col < g->bitmap.width; col++) {
                int px = x + g->bitmap_left + (int)col;
                if (px < 0 || px >= img->w)
                    continue;
                float a = g->bitmap.buffer[row * (unsigned)g->bitmap.pitch + col] / 255.0f * opacity;
                uint8_t *p = img->px + ((size_t)y * img->w + px) * img->channels;
                for (int ch = 0; ch < 3; ch++)
                    p[ch] = (uint8_t)(p[ch] + (rgb[ch] - p[ch]) * a + 0.5f);
            }
        }
        x += (int)(g->advance.x >> 6);
    }
}

/* Greedy word wrap into at most MAX_LINES lines of `max_w` pixels; the last
 * line ends in "..." if the title doesn't fit. Returns the line count. */
static int wrap(const char *title, int max_w, char *lines[MAX_LINES])
{
    int n = 0;
    const char *p = title;
    while (*p && n < MAX_LINES) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        size_t fit = 0, i = 0;
        for (;;) {
            size_t word_end = i;
            while (p[word_end] && p[word_end] != ' ')
                word_end++;
            if (text_width(p, word_end) > max_w && fit)
                break;
            fit = word_end;
            if (!p[word_end])
                break;
            i = word_end + 1;
        }
        bool last = n == MAX_LINES - 1 && p[fit];
        lines[n++] = last ? bs_xasprintf("%.*s...", (int)fit, p) : bs_xstrndup(p, fit);
        p += fit;
    }
    return n;
}

bs_image bs_title_card(const char *font_path, const char *title, int year, int w, int h)
{
    bs_image img = bs_image_new(w, h, 3);
    const uint8_t top[3] = {40, 40, 46}, bottom[3] = {18, 18, 22};
    bs_image_fill_gradient(&img, top, bottom);
    pthread_mutex_lock(&T.lock);
    if (font_path && title && load_face(font_path)) {
        int size = w * 46 / 480, pad = w / 12, line_h = size * 13 / 10;
        FT_Set_Pixel_Sizes(T.face, 0, (FT_UInt)size);
        char *lines[MAX_LINES];
        int n = wrap(title, w - 2 * pad, lines);
        int block = n * line_h;
        int y = h * 2 / 5 - block / 2 + size;
        const uint8_t text[3] = {240, 235, 225};
        for (int i = 0; i < n; i++, y += line_h) {
            size_t len = strlen(lines[i]);
            draw_text(&img, lines[i], len, (w - text_width(lines[i], len)) / 2, y, text, 1);
            free(lines[i]);
        }
        if (year > 0) {
            char buf[16];
            snprintf(buf, sizeof buf, "%d", year);
            FT_Set_Pixel_Sizes(T.face, 0, (FT_UInt)(size * 2 / 3));
            draw_text(&img, buf, strlen(buf), (w - text_width(buf, strlen(buf))) / 2, h - h / 12, text, 0.55f);
        }
    }
    pthread_mutex_unlock(&T.lock);
    return img;
}

void bs_title_card_shutdown(void)
{
    pthread_mutex_lock(&T.lock);
    if (T.face)
        FT_Done_Face(T.face);
    if (T.lib)
        FT_Done_FreeType(T.lib);
    free(T.path);
    T.face = NULL;
    T.lib = NULL;
    T.path = NULL;
    T.failed = false;
    pthread_mutex_unlock(&T.lock);
}
