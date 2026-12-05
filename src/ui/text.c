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
#include "ui/atlas_alloc.h"
#include "ui/cold_start.h"
#include "ui/face_table.h"
#include "ui/mono.h"
#include "ui/text_wrap.h"

#define ATLAS_SIZE 2048
#define GLYPH_SLOTS 8192 /* power of two */
#define WAYS 4           /* the caches below are 4-way set associative, least recently used out */
#define SHAPED_SETS 1024 /* power of two */
#define WRAP_SETS 512    /* power of two */
#define ELLIPSIS "\xe2\x80\xa6"
/* Faces bigger than this (a page's heading at 4K) aren't prewarmed: their
 * Latin-1 would take much of the atlas for a handful of strings. */
#define PREWARM_MAX_PX 64

static const char *const font_files[BS_FONT_WEIGHT_COUNT] = {
    "Inter-Regular.ttf",
    "Inter-Medium.ttf",
    "Inter-SemiBold.ttf",
};

/* One face per (weight, pixel size): face_table.h keeps which, by slot;
 * this is the slot's FreeType and HarfBuzz side (face NULL: none). */
typedef struct sized_face {
    FT_Face face;
    hb_font_t *hb;
    int warmed; /* bs_text_prewarm: code points below this are in the atlas */
} sized_face;

typedef struct glyph {
    uint32_t key; /* face index << 16 | glyph id; 0 = empty slot */
    short x, y, w, h;
    short left, top;
} glyph;

/* A shaped run, cached: every frame draws the same strings, and HarfBuzz
 * was most of the loop thread's frame CPU (ticket 27). */
typedef struct shaped {
    char *text; /* NULL = empty way */
    int len, face;
    uint32_t hash;
    long tick; /* last use, for least recently used out */
    unsigned n;
    uint32_t *gid, *cl;    /* glyph ids and clusters (byte offsets into text) */
    int32_t *xo, *yo, *xa; /* 26.6 */
} shaped;

/* A wrap, cached (O8): where bs_text_draw_wrapped breaks a string for a
 * face, scale, width and line count. */
typedef struct wrapped {
    char *text; /* NULL = empty way */
    int len, face, max_lines;
    float scale, width;
    uint32_t hash;
    long tick;
    int n;
    bs_wrap_line lines[BS_WRAP_MAX_LINES];
} wrapped;

struct bs_text {
    FT_Library ft;
    char *data[BS_FONT_WEIGHT_COUNT];
    long data_len[BS_FONT_WEIGHT_COUNT];
    bs_face_table table;
    sized_face faces[BS_FACE_TABLE_MAX];
    hb_buffer_t *buf;

    GLuint atlas;
    bs_atlas_alloc alloc;
    glyph *glyphs;
    int glyph_count;
    shaped *runs;
    wrapped *wraps;
    long tick;
    int32_t *sums; /* prefix sums for measuring (wrap_of) */
    int sums_cap;
    /* For the exit log. */
    long shaped_n, wrapped_n, glyphs_n, shelves_emptied, atlas_clears, warmed_n;
    double shape_ms, raster_ms;
};

static void run_free(shaped *r)
{
    free(r->text);
    free(r->gid); /* one block for every array */
    *r = (shaped){0};
}

static void caches_clear(bs_text *t)
{
    for (int i = 0; i < SHAPED_SETS * WAYS; i++)
        if (t->runs[i].text)
            run_free(&t->runs[i]);
    for (int i = 0; i < WRAP_SETS * WAYS; i++) {
        free(t->wraps[i].text);
        t->wraps[i] = (wrapped){0};
    }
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

/* Zeroes rows [y, y + h) of the atlas. */
static void atlas_zero(bs_text *t, int y, int h)
{
    unsigned char *zero = bs_xcalloc(ATLAS_SIZE, (size_t)h);
    glBindTexture(GL_TEXTURE_2D, t->atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, ATLAS_SIZE, h, GL_RED, GL_UNSIGNED_BYTE, zero);
    free(zero);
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
    t->glyph_count = 0;
    bs_atlas_alloc_init(&t->alloc, ATLAS_SIZE, 1);
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++)
        t->faces[i].warmed = 0;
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
    t->runs = bs_xcalloc(SHAPED_SETS * WAYS, sizeof(shaped));
    t->wraps = bs_xcalloc(WRAP_SETS * WAYS, sizeof(wrapped));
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

static void face_free(sized_face *f)
{
    if (f->face) {
        hb_font_destroy(f->hb);
        FT_Done_Face(f->face);
    }
    *f = (sized_face){0};
}

static void drop_faces(bs_text *t)
{
    if (t->runs)
        caches_clear(t); /* they name faces by index */
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++) {
        face_free(&t->faces[i]);
        bs_face_table_drop(&t->table, i);
    }
}

void bs_text_destroy(bs_text *t)
{
    if (!t)
        return;
    if (t->shaped_n)
        BS_LOG_I("ui", "text: %ld runs shaped in %.0f ms, %ld wraps, %ld glyphs rasterised in %.0f ms (%ld ahead of "
                       "need); atlas shelves emptied %ld times, the atlas cleared %ld times; %d font faces (%ld made, %ld "
                       "least recently used dropped)",
                 t->shaped_n, t->shape_ms, t->wrapped_n, t->glyphs_n, t->raster_ms, t->warmed_n,
                 t->shelves_emptied, t->atlas_clears, bs_face_table_live(&t->table), t->table.made,
                 t->table.evicted);
    drop_faces(t);
    if (t->buf)
        hb_buffer_destroy(t->buf);
    if (t->atlas)
        glDeleteTextures(1, &t->atlas);
    free(t->glyphs);
    free(t->runs);
    free(t->wraps);
    free(t->sums);
    for (int i = 0; i < BS_FONT_WEIGHT_COUNT; i++)
        free(t->data[i]);
    if (t->ft)
        FT_Done_FreeType(t->ft);
    free(t);
}

static glyph *glyph_slot(bs_text *t, uint32_t key);

/* Rebuilds the glyph table without the glyphs placed in atlas rows
 * [y0, y1) or of face slot `face` (-1: none); open addressing has no
 * deletes. */
static void glyphs_drop(bs_text *t, int y0, int y1, int face)
{
    glyph *old = t->glyphs;
    t->glyphs = bs_xcalloc(GLYPH_SLOTS, sizeof(glyph));
    t->glyph_count = 0;
    for (int i = 0; i < GLYPH_SLOTS; i++) {
        if (!old[i].key || (old[i].w && old[i].h && old[i].y >= y0 && old[i].y < y1) ||
            (int)(old[i].key >> 16) == face + 1)
            continue;
        glyph *slot = glyph_slot(t, old[i].key); /* fewer than before: always found */
        if (!slot)
            break;
        *slot = old[i];
        t->glyph_count++;
    }
    free(old);
}

/* Face slot `face` is given up (the least recently used, US-6): its
 * glyphs leave the table (their atlas rows age out by shelf, and draws
 * already queued still find them there), its shaped runs and wraps go,
 * since all of these name the face by slot and the slot is about to hold
 * another face. Nothing else is touched. */
static void face_evict(bs_text *t, int face)
{
    for (int i = 0; i < SHAPED_SETS * WAYS; i++)
        if (t->runs[i].text && t->runs[i].face == face)
            run_free(&t->runs[i]);
    for (int i = 0; i < WRAP_SETS * WAYS; i++)
        if (t->wraps[i].text && t->wraps[i].face == face) {
            free(t->wraps[i].text);
            t->wraps[i] = (wrapped){0};
        }
    glyphs_drop(t, 0, 0, face);
    face_free(&t->faces[face]);
}

/* The face for this weight at this pixel size, or -1. */
static int face_for(bs_text *t, bs_font_weight weight, int px)
{
    bs_face_find found = bs_face_table_find(&t->table, (int)weight, px);
    if (!found.made)
        return found.index;
    if (found.evicted >= 0)
        face_evict(t, found.evicted);
    sized_face *f = &t->faces[found.index];
    if (FT_New_Memory_Face(t->ft, (const FT_Byte *)t->data[weight], t->data_len[weight], 0, &f->face)) {
        *f = (sized_face){0};
        bs_face_table_drop(&t->table, found.index);
        return -1;
    }
    FT_Set_Pixel_Sizes(f->face, 0, (FT_UInt)px);
    f->hb = hb_ft_font_create_referenced(f->face);
    f->warmed = 0;
    return found.index;
}

/* The glyph's slot in the table, or the empty slot it would go in. */
static glyph *glyph_slot(bs_text *t, uint32_t key)
{
    uint32_t h = key * 2654435761u;
    for (uint32_t i = 0; i < GLYPH_SLOTS; i++) {
        glyph *g = &t->glyphs[(h + i) & (GLYPH_SLOTS - 1)];
        if (g->key == key || g->key == 0)
            return g;
    }
    return NULL;
}

/* Atlas rows [y0, y1) were emptied: their glyphs go, the table is rebuilt
 * (open addressing has no deletes), and the rows are zeroed so no old
 * glyph bleeds into a new one's filtering. */
static void drop_rows(bs_text *t, int y0, int y1)
{
    glyphs_drop(t, y0, y1, -1);
    atlas_zero(t, y0, y1 - y0);
    t->shelves_emptied++;
}

/* The glyph, rasterised into the atlas on first use. `frame` is the frame
 * it is drawn in, or -1 ahead of need (bs_text_prewarm), which never
 * empties a shelf: NULL then when there is no free room. */
static const glyph *glyph_get(bs_text *t, int face, unsigned gid, long frame)
{
    uint32_t key = ((uint32_t)(face + 1) << 16) | (gid & 0xffff);
    glyph *g = glyph_slot(t, key);
    if (g && g->key == key) {
        if (frame >= 0 && g->w && g->h)
            bs_atlas_alloc_touch(&t->alloc, g->y, frame);
        return g;
    }
    if (frame < 0 && t->glyph_count >= GLYPH_SLOTS / 2)
        return NULL;
    double t0 = bs_mono_ms();
    FT_Face ff = t->faces[face].face;
    if (FT_Load_Glyph(ff, gid, FT_LOAD_DEFAULT) || FT_Render_Glyph(ff->glyph, FT_RENDER_MODE_NORMAL))
        return NULL;
    FT_Bitmap *bm = &ff->glyph->bitmap;
    int w = (int)bm->width, hgt = (int)bm->rows;
    bs_atlas_place at = {0};
    if (w && hgt) {
        /* Ahead of need: free room only, and never past half the atlas,
         * which is left for what is drawn. */
        if (frame < 0 && t->alloc.next_y + hgt > ATLAS_SIZE / 2)
            return NULL;
        bool placed = bs_atlas_alloc_place(&t->alloc, w, hgt, frame < 0 ? 0 : frame, frame >= 0, &at);
        if (frame < 0 && !placed)
            return NULL;
        if (!placed || t->glyph_count >= GLYPH_SLOTS / 2) {
            /* Everything that fits is in use this frame: start over. */
            BS_LOG_D("ui", "glyph atlas full; clearing it");
            t->atlas_clears++;
            atlas_clear(t);
            if (!bs_atlas_alloc_place(&t->alloc, w, hgt, frame, true, &at))
                return NULL;
        } else if (at.empty_y1 > at.empty_y0) {
            drop_rows(t, at.empty_y0, at.empty_y1);
        }
        glBindTexture(GL_TEXTURE_2D, t->atlas);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, bm->pitch);
        glTexSubImage2D(GL_TEXTURE_2D, 0, at.x, at.y, w, hgt, GL_RED, GL_UNSIGNED_BYTE, bm->buffer);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }
    g = glyph_slot(t, key); /* the table may have been rebuilt */
    if (!g)
        return NULL;
    *g = (glyph){.key = key, .x = (short)at.x, .y = (short)at.y, .w = (short)w, .h = (short)hgt,
                 .left = (short)ff->glyph->bitmap_left, .top = (short)ff->glyph->bitmap_top};
    t->glyph_count++;
    t->glyphs_n++;
    t->raster_ms += bs_mono_ms() - t0;
    return g;
}

static int px_for(float size)
{
    int px = (int)lroundf(size * bs_gfx_view().scale);
    return px < 1 ? 1 : px;
}

static uint32_t hash_text(uint32_t h, const char *s, int len)
{
    for (int i = 0; i < len; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h;
}

/* Control characters and line separators in catalog text (Sonarr's
 * overviews have line feeds, UR-1) are shaped as spaces: Inter has no glyph
 * for them, so each would draw a box. Only the code points change; the
 * clusters, and so the wrap's byte offsets, stay. text_wrap.c breaks at
 * line feeds, carriage returns and tabs as at a space. */
static void blank_controls(hb_buffer_t *buf)
{
    unsigned n = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buf, &n);
    for (unsigned i = 0; i < n; i++) {
        uint32_t c = info[i].codepoint;
        if (c < 0x20 || c == 0x7f || c == 0x85 || c == 0x2028 || c == 0x2029)
            info[i].codepoint = ' ';
    }
}

/* s (len bytes) shaped with this face, from the cache or HarfBuzz. The
 * run stays valid until another `WAYS` runs of its set are used. */
static const shaped *shape_face(bs_text *t, int face, const char *s, int len)
{
    uint32_t h = hash_text(2166136261u ^ (uint32_t)face * 16777619u, s, len);
    shaped *set = &t->runs[(h & (SHAPED_SETS - 1)) * WAYS], *slot = NULL;
    for (int i = 0; i < WAYS; i++) {
        shaped *r = &set[i];
        if (r->text && r->hash == h && r->face == face && r->len == len && memcmp(r->text, s, (size_t)len) == 0) {
            r->tick = ++t->tick;
            return r;
        }
        if (!slot || !r->text || (slot->text && r->tick < slot->tick))
            slot = r; /* an empty way, else the least recently used */
    }
    if (slot->text)
        run_free(slot);
    double t0 = bs_mono_ms();
    hb_buffer_reset(t->buf);
    hb_buffer_add_utf8(t->buf, s, len, 0, len);
    blank_controls(t->buf);
    hb_buffer_guess_segment_properties(t->buf);
    hb_shape(t->faces[face].hb, t->buf, NULL, 0);
    unsigned n = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(t->buf, &n);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(t->buf, &n);
    size_t cap = n ? n : 1;
    uint32_t *block = bs_xmalloc(cap * 5 * sizeof(uint32_t));
    *slot = (shaped){.len = len, .face = face, .hash = h, .tick = ++t->tick, .n = n, .gid = block,
                     .cl = block + cap, .xo = (int32_t *)(block + 2 * cap), .yo = (int32_t *)(block + 3 * cap),
                     .xa = (int32_t *)(block + 4 * cap)};
    slot->text = bs_xmalloc((size_t)len + 1);
    memcpy(slot->text, s, (size_t)len);
    slot->text[len] = 0;
    for (unsigned i = 0; i < n; i++) {
        slot->gid[i] = info[i].codepoint;
        slot->cl[i] = info[i].cluster;
        slot->xo[i] = pos[i].x_offset;
        slot->yo[i] = pos[i].y_offset;
        slot->xa[i] = pos[i].x_advance;
    }
    t->shaped_n++;
    t->shape_ms += bs_mono_ms() - t0;
    return slot;
}

static const shaped *shape(bs_text *t, bs_font_weight weight, float size, const char *s, int len)
{
    int face = face_for(t, weight, px_for(size));
    return face < 0 ? NULL : shape_face(t, face, s, len);
}

/* Advance (26.6) of the glyphs whose cluster is in [a, b). */
static int32_t run_advance(const shaped *r, uint32_t a, uint32_t b)
{
    int32_t adv = 0;
    for (unsigned i = 0; i < r->n; i++)
        if (r->cl[i] >= a && r->cl[i] < b)
            adv += r->xa[i];
    return adv;
}

float bs_text_width(bs_text *t, bs_font_weight weight, float size, const char *s)
{
    int len = (int)strlen(s);
    const shaped *r = shape(t, weight, size, s, len);
    return r ? (float)run_advance(r, 0, (uint32_t)len) / 64.0f / bs_gfx_view().scale : 0;
}

/* Draws the glyphs of r whose cluster is in [a, b), the pen starting at
 * window pixel `pen`; returns the pen after them. */
static float draw_glyphs(bs_text *t, const shaped *r, uint32_t a, uint32_t b, float pen, float base, bs_color color)
{
    bs_gfx_set_atlas(t->atlas, ATLAS_SIZE);
    const float inv = 1.0f / ATLAS_SIZE;
    long frame = bs_gfx_frame_number();
    for (unsigned i = 0; i < r->n; i++) {
        if (r->cl[i] < a || r->cl[i] >= b)
            continue;
        float gx = pen + (float)r->xo[i] / 64.0f, gy = base - (float)r->yo[i] / 64.0f;
        pen += (float)r->xa[i] / 64.0f;
        /* Rasterising may empty a shelf or clear the atlas, but never
         * touches the shaped run. */
        const glyph *g = glyph_get(t, r->face, r->gid[i], frame);
        if (!g || !g->w)
            continue;
        float qx = roundf(gx + g->left), qy = roundf(gy - g->top);
        bs_gfx_glyph(qx, qy, g->w, g->h, g->x * inv, g->y * inv, (g->x + g->w) * inv, (g->y + g->h) * inv, color);
    }
    return pen;
}

void bs_text_draw(bs_text *t, bs_font_weight weight, float size, float x, float baseline, const char *s,
                  bs_color color)
{
    int len = (int)strlen(s);
    const shaped *r = shape(t, weight, size, s, len);
    if (!r)
        return;
    bs_view v = bs_gfx_view();
    draw_glyphs(t, r, 0, (uint32_t)len, roundf(x * v.scale + v.off_x), roundf(baseline * v.scale + v.off_y), color);
}

/* Measuring for text_wrap.c: prefix sums of the whole string's advances by
 * byte offset, so a width is one subtraction (canvas units). */
typedef struct measure_ctx {
    const int32_t *sums;
    float inv; /* 1 / (64 * scale) */
} measure_ctx;

static float measure(void *ctx, int start, int end)
{
    const measure_ctx *m = ctx;
    return (float)(m->sums[end] - m->sums[start]) * m->inv;
}

/* Where this string breaks, from the cache or text_wrap.c. `r` is the
 * string shaped with `face`. */
static const wrapped *wrap_of(bs_text *t, int face, const shaped *r, const char *s, int len, float width,
                              int max_lines)
{
    float scale = bs_gfx_view().scale;
    uint32_t wb, sb;
    memcpy(&wb, &width, sizeof wb);
    memcpy(&sb, &scale, sizeof sb);
    uint32_t h = hash_text(2166136261u ^ (uint32_t)face * 16777619u, s, len);
    h = (h ^ wb) * 16777619u;
    h = (h ^ sb ^ (uint32_t)max_lines) * 16777619u;
    wrapped *set = &t->wraps[(h & (WRAP_SETS - 1)) * WAYS], *slot = NULL;
    for (int i = 0; i < WAYS; i++) {
        wrapped *w = &set[i];
        if (w->text && w->hash == h && w->face == face && w->len == len && w->width == width &&
            w->scale == scale && w->max_lines == max_lines && memcmp(w->text, s, (size_t)len) == 0) {
            w->tick = ++t->tick;
            return w;
        }
        if (!slot || !w->text || (slot->text && w->tick < slot->tick))
            slot = w;
    }
    /* Prefix sums by byte offset (any glyph order: by cluster). */
    if (t->sums_cap < len + 1) {
        free(t->sums);
        t->sums_cap = len + 1 > 256 ? len + 1 : 256;
        t->sums = bs_xmalloc((size_t)t->sums_cap * sizeof *t->sums);
    }
    memset(t->sums, 0, (size_t)(len + 1) * sizeof *t->sums);
    for (unsigned i = 0; i < r->n; i++)
        if (r->cl[i] < (uint32_t)len)
            t->sums[r->cl[i] + 1] += r->xa[i];
    for (int i = 1; i <= len; i++)
        t->sums[i] += t->sums[i - 1];
    measure_ctx m = {t->sums, 1.0f / (64.0f * scale)};
    const shaped *e = shape_face(t, face, ELLIPSIS, 3);
    float ellipsis_w = e ? (float)run_advance(e, 0, 3) * m.inv : 0;
    bs_wrap_line lines[BS_WRAP_MAX_LINES];
    int n = bs_text_wrap(s, len, width, max_lines, measure, &m, ellipsis_w, lines);
    free(slot->text);
    *slot = (wrapped){.len = len, .face = face, .max_lines = max_lines, .scale = scale, .width = width, .hash = h,
                      .tick = ++t->tick, .n = n};
    memcpy(slot->lines, lines, sizeof lines);
    slot->text = bs_xmalloc((size_t)len + 1);
    memcpy(slot->text, s, (size_t)len);
    slot->text[len] = 0;
    t->wrapped_n++;
    return slot;
}

int bs_text_draw_wrapped(bs_text *t, bs_font_weight weight, float size, float x, float baseline, float width,
                         float line_height, int max_lines, bs_text_align align, const char *s, bs_color color)
{
    int len = (int)strlen(s);
    int face = face_for(t, weight, px_for(size));
    if (face < 0 || max_lines <= 0)
        return 0;
    const wrapped *w = wrap_of(t, face, shape_face(t, face, s, len), s, len, width, max_lines);
    int n = w->n;
    bs_wrap_line lines[BS_WRAP_MAX_LINES];
    memcpy(lines, w->lines, sizeof lines);
    bs_view v = bs_gfx_view();
    for (int i = 0; i < n; i++) {
        const bs_wrap_line *l = &lines[i];
        uint32_t a = (uint32_t)l->start, b = (uint32_t)(l->start + l->len);
        /* Looked up again for each use: a lookup may evict another run of
         * its set, but never the most recently used one. */
        float line_px = (float)run_advance(shape_face(t, face, s, len), a, b) / 64.0f;
        if (l->ellipsis)
            line_px += (float)run_advance(shape_face(t, face, ELLIPSIS, 3), 0, 3) / 64.0f;
        float dx = align == BS_ALIGN_CENTER ? (width - line_px / v.scale) / 2 : 0;
        float pen = roundf((x + dx) * v.scale + v.off_x);
        float base = roundf((baseline + (float)i * line_height) * v.scale + v.off_y);
        pen = draw_glyphs(t, shape_face(t, face, s, len), a, b, pen, base, color);
        if (l->ellipsis)
            draw_glyphs(t, shape_face(t, face, ELLIPSIS, 3), 0, 3, pen, base, color);
    }
    return n;
}

int bs_text_wrapped_lines(bs_text *t, bs_font_weight weight, float size, float width, int max_lines, const char *s)
{
    int len = (int)strlen(s);
    int face = face_for(t, weight, px_for(size));
    if (face < 0 || max_lines <= 0)
        return 0;
    return wrap_of(t, face, shape_face(t, face, s, len), s, len, width, max_lines)->n;
}

bool bs_text_prewarm(bs_text *t, double budget_ms)
{
    double t0 = bs_mono_ms();
    for (int f = 0; f < BS_FACE_TABLE_MAX; f++) {
        sized_face *sf = &t->faces[f];
        if (!sf->face || t->table.slot[f].px > PREWARM_MAX_PX)
            continue;
        /* Printable ASCII and Latin-1: what titles mostly are. */
        while (sf->warmed <= 0xff) {
            unsigned cp = sf->warmed < 0x20 ? 0x20 : (unsigned)sf->warmed;
            if (cp >= 0x7f && cp < 0xa0)
                cp = 0xa0;
            sf->warmed = (int)cp + 1;
            unsigned gid = FT_Get_Char_Index(sf->face, cp);
            if (!gid)
                continue;
            uint32_t key = ((uint32_t)(f + 1) << 16) | (gid & 0xffff);
            const glyph *g = glyph_slot(t, key);
            if (g && g->key == key)
                continue;
            if (!glyph_get(t, f, gid, -1)) {
                sf->warmed = 0x100; /* no room to spare: done with this face */
                break;
            }
            t->warmed_n++;
            if (bs_mono_ms() - t0 >= budget_ms)
                return true;
        }
    }
    return false;
}
