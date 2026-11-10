/* HarfBuzz + FreeType text with an R8 glyph atlas; see text.h. */
#include "ui/text.h"

#include <epoxy/gl.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>
#include <hb.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/platform.h"
#include "ui/cold_start.h"

#define ATLAS_SIZE 2048
#define GLYPH_SLOTS 8192 /* power of two */
#define MAX_SIZES 32
#define SHAPED_SLOTS 4096 /* power of two */

static const char *const font_files[BS_FONT_WEIGHT_COUNT] = {
    "Inter-Regular.ttf",
    "Inter-Medium.ttf",
    "Inter-SemiBold.ttf",
};

/* One face per (weight, pixel size). */
typedef struct sized_face {
    int weight;
    int px;
    FT_Face face;
    hb_font_t *hb;
} sized_face;

typedef struct glyph {
    uint32_t key; /* face index << 16 | glyph id; 0 = empty slot */
    short x, y, w, h;
    short left, top;
} glyph;

/* A shaped run, cached: every frame draws (and wraps) the same strings, and
 * HarfBuzz was most of the loop thread's frame CPU (ticket 27). */
typedef struct shaped {
    char *text; /* NULL = empty slot */
    int len, face;
    uint32_t hash;
    unsigned n;
    uint32_t *gid;
    int32_t *xo, *yo, *xa; /* 26.6 */
} shaped;

struct bs_text {
    FT_Library ft;
    char *data[BS_FONT_WEIGHT_COUNT];
    long data_len[BS_FONT_WEIGHT_COUNT];
    sized_face faces[MAX_SIZES];
    int face_count;
    hb_buffer_t *buf;

    GLuint atlas;
    int pack_x, pack_y, pack_row_h;
    glyph *glyphs;
    shaped *runs;
    int run_count;
};

static void runs_clear(bs_text *t)
{
    for (int i = 0; i < SHAPED_SLOTS; i++) {
        shaped *r = &t->runs[i];
        if (!r->text)
            continue;
        free(r->text);
        free(r->gid);
        free(r->xo);
        free(r->yo);
        free(r->xa);
        *r = (shaped){0};
    }
    t->run_count = 0;
}

static bool read_whole(const char *path, char **data, long *len)
{
    FILE *f = bs_osfile_open_read(path);
    if (!f)
        return false;
    bool ok = fseek(f, 0, SEEK_END) == 0 && (*len = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0;
    if (ok) {
        *data = bs_xmalloc((size_t)*len);
        ok = fread(*data, 1, (size_t)*len, f) == (size_t)*len;
        if (!ok) {
            free(*data);
            *data = NULL;
        }
    }
    fclose(f);
    return ok;
}

static void atlas_clear(bs_text *t)
{
    bs_gfx_flush(); /* draws already queued still see the old glyphs */
    unsigned char *zero = bs_xcalloc(ATLAS_SIZE, ATLAS_SIZE);
    glBindTexture(GL_TEXTURE_2D, t->atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, ATLAS_SIZE, ATLAS_SIZE, 0, GL_RED, GL_UNSIGNED_BYTE, zero);
    free(zero);
    memset(t->glyphs, 0, sizeof(glyph) * GLYPH_SLOTS);
    t->pack_x = t->pack_y = t->pack_row_h = 0;
}

bs_text *bs_text_create(const char *font_dir, char **error)
{
    bs_text *t = bs_xcalloc(1, sizeof *t);
    if (FT_Init_FreeType(&t->ft)) {
        *error = bs_xstrdup("FreeType didn't start");
        free(t);
        return NULL;
    }
    for (int i = 0; i < BS_FONT_WEIGHT_COUNT; i++) {
        bs_path_style style = bs_host_fs()->path_style;
        char *path = bs_path_join(style, font_dir, font_files[i]);
        bool ok = read_whole(path, &t->data[i], &t->data_len[i]);
        if (!ok) {
            char *shown = bs_path_display(style, path);
            *error = bs_xasprintf("the font %s can't be read; reinstall bigscreen", shown);
            free(shown);
            free(path);
            bs_text_destroy(t);
            return NULL;
        }
        free(path);
    }
    t->buf = hb_buffer_create();
    t->glyphs = bs_xcalloc(GLYPH_SLOTS, sizeof(glyph));
    t->runs = bs_xcalloc(SHAPED_SLOTS, sizeof(shaped));
    glGenTextures(1, &t->atlas);
    glBindTexture(GL_TEXTURE_2D, t->atlas);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    atlas_clear(t);
    bs_cold_mark(BS_COLD_FONTS);
    return t;
}

static void drop_faces(bs_text *t)
{
    if (t->runs)
        runs_clear(t); /* they name faces by index */
    for (int i = 0; i < t->face_count; i++) {
        hb_font_destroy(t->faces[i].hb);
        FT_Done_Face(t->faces[i].face);
    }
    t->face_count = 0;
}

void bs_text_destroy(bs_text *t)
{
    if (!t)
        return;
    drop_faces(t);
    if (t->buf)
        hb_buffer_destroy(t->buf);
    if (t->atlas)
        glDeleteTextures(1, &t->atlas);
    free(t->glyphs);
    free(t->runs);
    for (int i = 0; i < BS_FONT_WEIGHT_COUNT; i++)
        free(t->data[i]);
    if (t->ft)
        FT_Done_FreeType(t->ft);
    free(t);
}

/* The face for this weight at this pixel size, or -1. */
static int face_for(bs_text *t, bs_font_weight weight, int px)
{
    for (int i = 0; i < t->face_count; i++)
        if (t->faces[i].weight == (int)weight && t->faces[i].px == px)
            return i;
    if (t->face_count == MAX_SIZES) {
        /* Many sizes means the window scale keeps changing: start over. */
        atlas_clear(t);
        drop_faces(t);
    }
    sized_face *f = &t->faces[t->face_count];
    if (FT_New_Memory_Face(t->ft, (const FT_Byte *)t->data[weight], t->data_len[weight], 0, &f->face))
        return -1;
    FT_Set_Pixel_Sizes(f->face, 0, (FT_UInt)px);
    f->hb = hb_ft_font_create_referenced(f->face);
    f->weight = (int)weight;
    f->px = px;
    return t->face_count++;
}

static const glyph *glyph_for(bs_text *t, int face, unsigned gid)
{
    uint32_t key = ((uint32_t)(face + 1) << 16) | (gid & 0xffff);
    for (int attempt = 0; attempt < 2; attempt++) {
        uint32_t h = key * 2654435761u;
        for (uint32_t i = 0; i < GLYPH_SLOTS; i++) {
            glyph *g = &t->glyphs[(h + i) & (GLYPH_SLOTS - 1)];
            if (g->key == key)
                return g;
            if (g->key != 0)
                continue;
            FT_Face ff = t->faces[face].face;
            if (FT_Load_Glyph(ff, gid, FT_LOAD_DEFAULT) || FT_Render_Glyph(ff->glyph, FT_RENDER_MODE_NORMAL))
                return NULL;
            FT_Bitmap *bm = &ff->glyph->bitmap;
            int w = (int)bm->width, hgt = (int)bm->rows;
            if (t->pack_x + w + 1 > ATLAS_SIZE) {
                t->pack_x = 0;
                t->pack_y += t->pack_row_h + 1;
                t->pack_row_h = 0;
            }
            if (t->pack_y + hgt + 1 > ATLAS_SIZE || i > GLYPH_SLOTS / 2)
                break; /* full: clear and try once more */
            *g = (glyph){.key = key, .x = (short)t->pack_x, .y = (short)t->pack_y, .w = (short)w, .h = (short)hgt,
                         .left = (short)ff->glyph->bitmap_left, .top = (short)ff->glyph->bitmap_top};
            if (w && hgt) {
                glBindTexture(GL_TEXTURE_2D, t->atlas);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, bm->pitch);
                glTexSubImage2D(GL_TEXTURE_2D, 0, t->pack_x, t->pack_y, w, hgt, GL_RED, GL_UNSIGNED_BYTE, bm->buffer);
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            }
            t->pack_x += w + 1;
            if (hgt > t->pack_row_h)
                t->pack_row_h = hgt;
            return g;
        }
        BS_LOG_D("ui", "glyph atlas full; clearing it");
        atlas_clear(t);
    }
    return NULL;
}

/* s (len bytes) shaped with this weight at this size, from the cache or
 * HarfBuzz; NULL if the face can't be loaded. Valid until the next call. */
static const shaped *shape(bs_text *t, bs_font_weight weight, float size, const char *s, int len)
{
    float scale = bs_gfx_view().scale;
    int px = (int)lroundf(size * scale);
    if (px < 1)
        px = 1;
    int face = face_for(t, weight, px);
    if (face < 0)
        return NULL;
    uint32_t h = 2166136261u ^ (uint32_t)face * 16777619u;
    for (int i = 0; i < len; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    shaped *slot = NULL;
    for (uint32_t i = 0; i < SHAPED_SLOTS; i++) {
        shaped *r = &t->runs[(h + i) & (SHAPED_SLOTS - 1)];
        if (!r->text) {
            slot = r;
            break;
        }
        if (r->hash == h && r->face == face && r->len == len && memcmp(r->text, s, (size_t)len) == 0)
            return r;
    }
    if (!slot || t->run_count >= SHAPED_SLOTS / 2) {
        runs_clear(t); /* full: start over */
        slot = &t->runs[h & (SHAPED_SLOTS - 1)];
    }
    hb_buffer_reset(t->buf);
    hb_buffer_add_utf8(t->buf, s, len, 0, len);
    hb_buffer_guess_segment_properties(t->buf);
    hb_shape(t->faces[face].hb, t->buf, NULL, 0);
    unsigned n = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(t->buf, &n);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(t->buf, &n);
    size_t cap = n ? n : 1;
    *slot = (shaped){.len = len, .face = face, .hash = h, .n = n, .gid = bs_xmalloc(cap * sizeof(uint32_t)),
                     .xo = bs_xmalloc(cap * sizeof(int32_t)), .yo = bs_xmalloc(cap * sizeof(int32_t)),
                     .xa = bs_xmalloc(cap * sizeof(int32_t))};
    slot->text = bs_xmalloc((size_t)len + 1);
    memcpy(slot->text, s, (size_t)len);
    slot->text[len] = 0;
    for (unsigned i = 0; i < n; i++) {
        slot->gid[i] = info[i].codepoint;
        slot->xo[i] = pos[i].x_offset;
        slot->yo[i] = pos[i].y_offset;
        slot->xa[i] = pos[i].x_advance;
    }
    t->run_count++;
    return slot;
}

static float width_n(bs_text *t, bs_font_weight weight, float size, const char *s, int len)
{
    const shaped *r = shape(t, weight, size, s, len);
    if (!r)
        return 0;
    int32_t adv = 0;
    for (unsigned i = 0; i < r->n; i++)
        adv += r->xa[i];
    return (float)adv / 64.0f / bs_gfx_view().scale;
}

float bs_text_width(bs_text *t, bs_font_weight weight, float size, const char *s)
{
    return width_n(t, weight, size, s, (int)strlen(s));
}

static void draw_n(bs_text *t, bs_font_weight weight, float size, float x, float baseline, const char *s, int len,
                   bs_color color)
{
    const shaped *r = shape(t, weight, size, s, len);
    if (!r)
        return;
    bs_view v = bs_gfx_view();
    float pen = roundf(x * v.scale + v.off_x), base = roundf(baseline * v.scale + v.off_y);
    bs_gfx_set_atlas(t->atlas, ATLAS_SIZE);
    const float inv = 1.0f / ATLAS_SIZE;
    /* Glyph lookups may clear the atlas, but not the shaped run. */
    for (unsigned i = 0; i < r->n; i++) {
        float gx = pen + (float)r->xo[i] / 64.0f, gy = base - (float)r->yo[i] / 64.0f;
        pen += (float)r->xa[i] / 64.0f;
        const glyph *g = glyph_for(t, r->face, r->gid[i]);
        if (!g || !g->w)
            continue;
        float qx = roundf(gx + g->left), qy = roundf(gy - g->top);
        bs_gfx_glyph(qx, qy, g->w, g->h, g->x * inv, g->y * inv, (g->x + g->w) * inv, (g->y + g->h) * inv, color);
    }
}

void bs_text_draw(bs_text *t, bs_font_weight weight, float size, float x, float baseline, const char *s,
                  bs_color color)
{
    draw_n(t, weight, size, x, baseline, s, (int)strlen(s), color);
}

static void draw_line(bs_text *t, bs_font_weight weight, float size, float x, float baseline, float width,
                      bs_text_align align, const char *s, int len, bs_color color)
{
    float dx = 0;
    if (align == BS_ALIGN_CENTER)
        dx = (width - width_n(t, weight, size, s, len)) / 2;
    draw_n(t, weight, size, x + dx, baseline, s, len, color);
}

/* Length of the UTF-8 prefix of s[0..len) minus its last code point. */
static int back_one_codepoint(const char *s, int len)
{
    while (len > 0) {
        len--;
        if (((unsigned char)s[len] & 0xc0) != 0x80)
            break;
    }
    return len;
}

int bs_text_draw_wrapped(bs_text *t, bs_font_weight weight, float size, float x, float baseline, float width,
                         float line_height, int max_lines, bs_text_align align, const char *s, bs_color color)
{
    int total = (int)strlen(s);
    int start = 0, lines = 0;
    while (start < total && lines < max_lines) {
        while (start < total && s[start] == ' ')
            start++;
        if (start >= total)
            break;
        /* Greedy: extend word by word while it fits. */
        int end = start, best = -1;
        while (end < total) {
            int next = end;
            while (next < total && s[next] == ' ')
                next++;
            while (next < total && s[next] != ' ')
                next++;
            if (width_n(t, weight, size, s + start, next - start) > width)
                break;
            best = end = next;
        }
        bool last_line = lines == max_lines - 1;
        int rest = best < 0 ? start : best;
        while (rest < total && s[rest] == ' ')
            rest++;
        bool overflow = best < 0 || (last_line && rest < total);
        float y = baseline + (float)lines * line_height;
        if (!overflow) {
            draw_line(t, weight, size, x, y, width, align, s + start, best - start, color);
            start = best;
        } else {
            /* Cut by code points until the line plus "…" fits. */
            int len = total - start;
            char tmp[1024];
            for (;;) {
                if (len > (int)sizeof tmp - 4)
                    len = (int)sizeof tmp - 4;
                while (len > 0 && s[start + len - 1] == ' ')
                    len--;
                memcpy(tmp, s + start, (size_t)len);
                memcpy(tmp + len, "\xe2\x80\xa6", 3);
                if (len == 0 || width_n(t, weight, size, tmp, len + 3) <= width)
                    break;
                len = back_one_codepoint(s + start, len);
            }
            draw_line(t, weight, size, x, y, width, align, tmp, len + 3, color);
            lines++;
            break;
        }
        lines++;
    }
    return lines;
}
