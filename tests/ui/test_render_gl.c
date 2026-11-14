/*
 * The rendering files with a real GL context (UR-7): gfx.c's frame
 * assembly, text.c's shaping and face table, textures.c's scheduling, and
 * the glyph atlas allocator under text.c's pressure. Built only where EGL
 * is found (Linux; never in the Windows cross build). The frames go to an
 * offscreen pbuffer on Mesa's surfaceless platform or an EGL device
 * (render_gl_support.c): no window opens and nothing connects to the
 * desktop session. Exits 77 (meson: skipped) when no such context can be
 * made. The art store serves one in-memory JPEG for every key; uploads run
 * on the loop thread, as on Windows.
 *
 * The cases started as the code review's headless harnesses (review UR,
 * work-ur/: hbtest.c, tint_t.c, text_t.c, tex_t.c, fb_t.c, atlas_t.c),
 * turned into checks of what should happen. Where a finding is real today
 * the case is marked `known` with its finding ID: a failure then prints
 * "KNOWN (UR-n)" and does not fail the run, and a known case that passes
 * prints "UNEXPECTED PASS (UR-n)" (also not a failure) so whoever fixed it
 * notices and clears the mark.
 *
 * Fixing a finding: run the case alone (below), make the fix, see
 * "UNEXPECTED PASS", set its `known` to NULL in `cases[]`, and say so in
 * the ticket. From then on a failure fails the suite.
 *
 * Adding a case: write `static void case_xxx(void)` with CHECK()s from
 * test.h (a GL context is current; draw with bs_gfx_begin / bs_gfx_end and
 * read back with read_rgba, or make a bs_textures with new_textures()),
 * then add {"xxx", case_xxx, NULL or "UR-n"} to `cases[]`. Keys starting
 * "missing-" have no art file and "bad-" a file that will not decode
 * (render_gl_support.c). Keep a case under a couple of seconds.
 *
 * Running: `meson test -C build test_render_gl -v`, or the binary itself
 * with case names to run only those (`build/tests/test_render_gl tint_nothing
 * fb_grows`). test_render_gl_stress (stress, meant for the sanitizer
 * builds) is the review's stress_t.c.
 */
#include <epoxy/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "../test.h"
#include "core/log.h"
#include "render_gl_support.h"
#include "ui/atlas_alloc.h"
#include "ui/face_table.h"
#include "ui/gfx.h"
#include "ui/gfx_testing.h"
#include "ui/grid_layout.h"
#include "ui/loop_rules.h"
#include "ui/program_cache.h"
#include "ui/renderer.h"
#include "ui/text.h"
#include "ui/texture_rules.h"
#include "ui/texture_sched.h"
#include "ui/textures.h"
#include "ui/textures_stats.h"
#include "ui/upload_loop.h"

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

/* ---- Helpers ---------------------------------------------------------------- */

/* The framebuffer's pixels, w x h from the bottom-left corner (malloc'd). */
static unsigned char *read_rgba(int w, int h)
{
    unsigned char *px = malloc((size_t)w * (size_t)h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    return px;
}

static bs_textures *new_textures(void) { return bs_textures_create("/nonexistent-art", NULL); }

/* The last "text: ..." line text.c logs (at bs_text_destroy: its counts),
 * and the "won't decode" lines textures.c's loaders log. */
static char text_line[1024];
static atomic_int bad_lines;
static int link_errors; /* "... didn't link" lines logged */
static int first_cards_made; /* "storage for the first cards made" lines logged */
static void log_sink(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self;
    if (strstr(message, "won't decode"))
        atomic_fetch_add(&bad_lines, 1);
    if (!strncmp(message, "text: ", 6))
        snprintf(text_line, sizeof text_line, "%s", message);
    if (strstr(message, "didn't link"))
        link_errors++;
    if (strstr(message, "storage for the first cards made"))
        first_cards_made++;
    if (level <= BS_LOG_WARN)
        fprintf(stderr, "[%s] %s\n", module, message);
}

typedef struct text_counts {
    long shaped, clears, faces, evicted;
} text_counts;

/* Destroys `t` and reads its exit line. */
static text_counts text_done(bs_text *t)
{
    text_line[0] = 0;
    bs_text_destroy(t);
    text_counts c = {-1, -1, -1, -1};
    const char *p;
    if ((p = strstr(text_line, "text: ")))
        sscanf(p, "text: %ld runs shaped", &c.shaped);
    if ((p = strstr(text_line, "the atlas cleared ")))
        sscanf(p, "the atlas cleared %ld times", &c.clears);
    if ((p = strstr(text_line, "times; ")))
        sscanf(p, "times; %ld font faces", &c.faces);
    if ((p = strstr(text_line, " made, ")))
        sscanf(p, " made, %ld least recently used dropped", &c.evicted);
    if (c.shaped < 0)
        fprintf(stderr, "  no counts in text.c's exit line: \"%s\"\n", text_line);
    return c;
}

static bs_text *new_text(void)
{
    char *err = NULL;
    bs_text *t = bs_text_create(rgl_font_dir(), &err);
    CHECK_AT(t != NULL, __FILE__, __LINE__, "bs_text_create: %s", err ? err : "?");
    free(err);
    return t;
}

/* ---- Text: control characters and coverage (UR-1, UR-18; hbtest.c) --------- */

#define TW 1920
#define TH 1080

/* `s` drawn alone at 34 px, the frame read back. */
static unsigned char *text_pixels(bs_text *t, const char *s)
{
    bs_gfx_begin(TW, TH, bs_view_fit(TW, TH), BS_COLOR_BG);
    bs_text_draw(t, BS_FONT_REGULAR, 34, 200, 300, s, BS_COLOR_TEXT);
    bs_gfx_end();
    return read_rgba(TW, TH);
}

/* Whether `a` and `b` draw the same pixels. */
static bool same_drawing(bs_text *t, const char *a, const char *b)
{
    unsigned char *pa = text_pixels(t, a), *pb = text_pixels(t, b);
    bool same = memcmp(pa, pb, (size_t)TW * TH * 4) == 0;
    free(pa);
    free(pb);
    return same;
}

#define NOTDEF "\xf4\x8f\xbf\xbd" /* U+10FFFD: Inter has no glyph for it (it has U+E000), so .notdef (glyph 0) */

static void case_text_control_chars(void)
{
    bs_text *t = new_text();
    if (!t)
        return;
    /* What a line feed draws today: the same box as a code point Inter lacks. */
    bool box = same_drawing(t, "A\nB", "A" NOTDEF "B");
    fprintf(stderr, "  \"A\\nB\" draws %s\n", box ? ".notdef between the letters (a box)" : "no box");
    CHECK_AT(same_drawing(t, "A\nB", "A B"), __FILE__, __LINE__, "\"A\\nB\" does not draw as \"A B\"");
    CHECK_AT(same_drawing(t, "A\r\nB", "A  B"), __FILE__, __LINE__, "\"A\\r\\nB\" does not draw as \"A  B\"");
    CHECK_AT(same_drawing(t, "A\tB", "A B"), __FILE__, __LINE__, "\"A\\tB\" does not draw as \"A B\"");
    CHECK(fabsf(bs_text_width(t, BS_FONT_REGULAR, 34, "A\nB") - bs_text_width(t, BS_FONT_REGULAR, 34, "A B")) < 0.01f);
    bs_text_destroy(t);
}

/* Latin text Inter has: no box. */
static void case_text_latin(void)
{
    bs_text *t = new_text();
    if (!t)
        return;
    CHECK(!same_drawing(t, "caf\xc3\xa9", "caf" NOTDEF));         /* é */
    CHECK(!same_drawing(t, "A\xc2\xa0" "B", "A" NOTDEF "B"));     /* a no-break space */
    CHECK(bs_text_width(t, BS_FONT_REGULAR, 34, "\xff\xfe") >= 0); /* bad UTF-8: drawn as something, no crash */
    unsigned char *px = text_pixels(t, "\xff\xfe");
    free(px);
    bs_text_destroy(t);
}

/* Scripts Inter lacks (one font, no fallback): boxes. Needs design (UR-18);
 * no item of batch 8 changes it. */
static void case_text_other_scripts(void)
{
    bs_text *t = new_text();
    if (!t)
        return;
    CHECK_AT(!same_drawing(t, "\xe6\x97\xa5\xe6\x9c\xac", NOTDEF NOTDEF), __FILE__, __LINE__,
             "Japanese draws as two boxes");
    CHECK_AT(!same_drawing(t, "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d", NOTDEF NOTDEF NOTDEF NOTDEF), __FILE__, __LINE__,
             "Hebrew draws as four boxes");
    bs_text_destroy(t);
}

/* ---- gfx: an overlay's dim over a screen that drew nothing (UR-2; tint_t.c) -- */

/* A corner of a white "video" under a 0.6 dim, with a quad drawn under
 * the tint first (1), nothing (0), or only a base layer (2: a clear
 * full-width band the base pass takes); an overlay's scrim in the middle. */
static float tint_corner(int content_drew)
{
    int W = 640, H = 360;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, W, H);
    glClearColor(1, 1, 1, 1); /* the "video": white */
    glClear(GL_COLOR_BUFFER_BIT);
    bs_gfx_begin_over(W, H, bs_view_fit(W, H));
    bs_gfx_tint tint = {.dim_rect = {0, 0, BS_CANVAS_W, BS_CANVAS_H}, .dim_alpha = 0.6f};
    bs_gfx_set_tint(&tint);
    if (content_drew == 1) /* the content painter draws something small (a pill) under the tint */
        bs_gfx_rrect((bs_rect){900, 500, 100, 40}, 10, (bs_color){0, 0, 0, 1}, (bs_color){0, 0, 0, 1});
    else if (content_drew == 2) /* only base layers (the hold's fade through black, at 0) */
        bs_gfx_hgradient((bs_rect){0, 0, BS_CANVAS_W, 200}, (bs_color){0, 0, 0, 0}, (bs_color){0, 0, 0, 0});
    /* else the content painter draws nothing (playing, controls hidden) */
    bs_gfx_set_alpha(1);
    bs_gfx_set_tint(NULL);
    /* the overlay's painter: a small scrim in the middle */
    bs_gfx_soft_rect((bs_rect){800, 400, 300, 200}, 20, 10, (bs_color){0, 0, 0, 0.85f});
    bs_gfx_end();
    unsigned char px[4];
    glReadPixels(10, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); /* far from both shapes */
    return px[0] / 255.0f;
}

static void case_tint_over_quad(void)
{
    float v = tint_corner(1);
    CHECK_AT(fabsf(v - 0.40f) < 0.02f, __FILE__, __LINE__, "corner %.2f, expected 0.40", v);
}

static void case_tint_nothing(void)
{
    float v = tint_corner(0);
    CHECK_AT(fabsf(v - 0.40f) < 0.02f, __FILE__, __LINE__, "corner %.2f, expected 0.40 (the dim is lost)", v);
}

static void case_tint_base_only(void)
{
    float v = tint_corner(2);
    CHECK_AT(fabsf(v - 0.40f) < 0.02f, __FILE__, __LINE__, "corner %.2f, expected 0.40 (the dim is lost)", v);
}

/* ---- gfx: the GL state libmpv is handed (UR-10) ----------------------------- */

/* A 2x2 texture of one colour (RGBA bytes). */
static GLuint solid_texture(const unsigned char rgba[4])
{
    unsigned char px[16];
    for (int i = 0; i < 4; i++)
        memcpy(px + 4 * i, rgba, 4);
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindTexture(GL_TEXTURE_2D, 0);
    return t;
}

/* After bs_gfx_end, what the next frame's mpv_render_context_render gets:
 * GL's defaults (mpv/render_gl.h asks for them, GL_BLEND by name). The
 * frame draws text (unpack alignment 1), a cross-fade's two images in the
 * base pass (units 1, 2), art as a quad (unit 0) and an icon-like mask. */
static void case_gl_state_after_end(void)
{
    bs_text *t = new_text();
    if (!t)
        return;
    GLuint a = solid_texture((unsigned char[4]){255, 0, 0, 255}), b = solid_texture((unsigned char[4]){0, 0, 255, 255});
    bs_gfx_begin(TW, TH, bs_view_fit(TW, TH), BS_COLOR_BG);
    bs_gfx_image((bs_rect){0, 0, BS_CANVAS_W, BS_CANVAS_H}, 0, a, 1);
    bs_gfx_image((bs_rect){0, 0, BS_CANVAS_W, BS_CANVAS_H}, 0, b, 0.5f);
    bs_gfx_image((bs_rect){100, 100, 200, 300}, 12, a, 1);
    bs_text_draw(t, BS_FONT_REGULAR, 34, 200, 600, "State left for libmpv", BS_COLOR_TEXT);
    bs_gfx_end();
    GLint v = -1;
    CHECK_AT(!glIsEnabled(GL_BLEND), __FILE__, __LINE__, "GL_BLEND left on");
    glGetIntegerv(GL_CURRENT_PROGRAM, &v);
    CHECK_AT(v == 0, __FILE__, __LINE__, "program %d left in use", v);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &v);
    CHECK_AT(v == 0, __FILE__, __LINE__, "vertex array %d left bound", v);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &v);
    CHECK_AT(v == 0, __FILE__, __LINE__, "array buffer %d left bound", v);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &v);
    CHECK_AT(v == GL_TEXTURE0, __FILE__, __LINE__, "active texture unit %d, expected 0", v - GL_TEXTURE0);
    for (int u = 0; u < 5; u++) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)u);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &v);
        CHECK_AT(v == 0, __FILE__, __LINE__, "texture %d left bound on unit %d", v, u);
    }
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &v);
    CHECK_AT(v == 4, __FILE__, __LINE__, "GL_UNPACK_ALIGNMENT %d, expected 4", v);
    /* And the next frame still draws: begin() sets ours again. */
    bs_gfx_begin(TW, TH, bs_view_fit(TW, TH), (bs_color){0, 0, 0, 1});
    bs_gfx_image((bs_rect){100, 100, 200, 300}, 12, a, 1);
    bs_gfx_end();
    unsigned char px[4];
    glReadPixels(TW * 200 / 1920, TH - TH * 250 / 1080, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
    CHECK_AT(px[0] > 250 && px[2] < 5, __FILE__, __LINE__, "the art after a reset reads %d,%d,%d", px[0], px[1], px[2]);
    glDeleteTextures(1, &a);
    glDeleteTextures(1, &b);
    bs_text_destroy(t);
}

/* ---- gfx: a base program that doesn't link (UR-17) ------------------------- */

/* glLinkProgram through libepoxy's pointer, made to fail while `fail_links`
 * is set: an uncompiled shader attached is a link error on every driver. */
static PFNGLLINKPROGRAMPROC real_link;
static bool fail_links;
static int links_failed;
static void GLAPIENTRY failing_link(GLuint prog)
{
    if (fail_links) {
        GLuint bad = glCreateShader(GL_FRAGMENT_SHADER);
        glAttachShader(prog, bad);
        glDeleteShader(bad);
        links_failed++;
    }
    real_link(prog);
}

/* A full-width band of each kind the base pass takes (a gradient across,
 * one down, an image) over the clear colour; the middle stays clear. */
static void link_fail_frame(GLuint red, bool shaded)
{
    bs_gfx_begin(TW, TH, bs_view_fit(TW, TH), (bs_color){0, 0, 1, 1});
    if (!shaded) {
        bs_gfx_hgradient((bs_rect){0, 0, BS_CANVAS_W, 200}, (bs_color){0, 1, 0, 1}, (bs_color){0, 1, 0, 1});
        bs_gfx_rrect((bs_rect){0, 300, BS_CANVAS_W, 200}, 0, (bs_color){1, 1, 0, 1}, (bs_color){1, 1, 0, 1});
        bs_gfx_image((bs_rect){0, 880, BS_CANVAS_W, 200}, 0, red, 1);
    } else { /* gradients that vary, partly transparent, over each other */
        bs_gfx_hgradient((bs_rect){0, 0, BS_CANVAS_W, 600}, (bs_color){0, 1, 0, 1}, (bs_color){1, 0, 0, 0.2f});
        bs_gfx_rrect((bs_rect){0, 300, BS_CANVAS_W, 500}, 0, (bs_color){1, 1, 0, 0.9f}, (bs_color){0, 0, 0, 0.3f});
        bs_gfx_image((bs_rect){0, 700, BS_CANVAS_W, 300}, 0, red, 0.6f);
    }
    bs_gfx_end();
}

static void case_base_link_fails(void)
{
    GLuint red = solid_texture((unsigned char[4]){255, 0, 0, 255});
    real_link = epoxy_glLinkProgram;
    epoxy_glLinkProgram = failing_link;
    fail_links = true;
    links_failed = link_errors = 0;
    for (int f = 0; f < 5; f++) {
        glClearColor(1, 0, 1, 1); /* what an undrawn frame would show */
        glClear(GL_COLOR_BUFFER_BIT);
        link_fail_frame(red, false);
    }
    link_fail_frame(red, true);
    unsigned char *fallback = read_rgba(TW, TH);
    fail_links = false;
    epoxy_glLinkProgram = real_link;
    fprintf(stderr, "  6 frames of one layer list: %d links tried, %d errors logged\n", links_failed, link_errors);
    CHECK_AT(links_failed == 1, __FILE__, __LINE__, "%d links of the failed program, expected 1", links_failed);
    CHECK_AT(link_errors == 1, __FILE__, __LINE__, "%d link errors logged, expected 1", link_errors);
    /* The varying frame matches what the same calls draw as quads (a
     * clear quad first closes the base pass) to within rounding. */
    bs_gfx_begin(TW, TH, bs_view_fit(TW, TH), (bs_color){0, 0, 1, 1});
    bs_gfx_rrect((bs_rect){10, 10, 10, 10}, 0, (bs_color){0, 0, 0, 0}, (bs_color){0, 0, 0, 0});
    bs_gfx_hgradient((bs_rect){0, 0, BS_CANVAS_W, 600}, (bs_color){0, 1, 0, 1}, (bs_color){1, 0, 0, 0.2f});
    bs_gfx_rrect((bs_rect){0, 300, BS_CANVAS_W, 500}, 0, (bs_color){1, 1, 0, 0.9f}, (bs_color){0, 0, 0, 0.3f});
    bs_gfx_image((bs_rect){0, 700, BS_CANVAS_W, 300}, 0, red, 0.6f);
    bs_gfx_end();
    unsigned char *quads = read_rgba(TW, TH);
    int worst = 0;
    for (size_t i = 0; i < (size_t)TW * TH * 4; i++) {
        int d = abs(fallback[i] - quads[i]);
        worst = d > worst ? d : worst;
    }
    CHECK_AT(worst <= 1, __FILE__, __LINE__, "the fallback differs from the quads by up to %d", worst);
    free(fallback);
    free(quads);
    /* The fallback: the clear colour, then the layers as quads. */
    link_fail_frame(red, false);
    unsigned char *px = read_rgba(TW, TH);
    const struct { int y; unsigned char r, g, b; const char *what; } at[] = {
        {TH - 100, 0, 255, 0, "the gradient across"},
        {TH - 400, 255, 255, 0, "the gradient down"},
        {TH - 700, 0, 0, 255, "the clear colour"},
        {TH - 980, 255, 0, 0, "the image"},
    };
    for (size_t i = 0; i < sizeof at / sizeof *at; i++) {
        const unsigned char *p = px + ((size_t)at[i].y * TW + TW / 2) * 4;
        bool ok = abs(p[0] - at[i].r) < 4 && abs(p[1] - at[i].g) < 4 && abs(p[2] - at[i].b) < 4;
        CHECK_AT(ok, __FILE__, __LINE__, "%s reads %d,%d,%d, expected %d,%d,%d", at[i].what, p[0], p[1], p[2], at[i].r,
                 at[i].g, at[i].b);
    }
    free(px);
    glDeleteTextures(1, &red);
}

/* ---- gfx: the warm-up keeps what it links (Codex R4A-1) -------------------- */

/* bs_gfx_prewarm run to the end, then every list it warmed drawn (looked up
 * in the program cache, as base_emit does) twice: none is built again. The
 * cache once held fewer programs than the list had signatures, so the last
 * one warmed pushed out the one before and playback's fade through black
 * linked it inside a frame. First in cases[], so no other case's lists
 * share the cache. */
static void case_prewarm_keeps_its_programs(void)
{
    int calls = 0;
    while (bs_gfx_prewarm() && calls < 1000)
        calls++;
    CHECK_AT(calls < 1000, __FILE__, __LINE__, "the warm-up hasn't finished after %d calls", calls);
    const char *const *sigs;
    int n = bs_gfx_prewarm_list(&sigs);
    int built = bs_gfx_base_builds();
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < n; i++) {
            int before = bs_gfx_base_builds();
            bool found = bs_gfx_base_lookup(sigs[i]);
            CHECK_AT(found, __FILE__, __LINE__, "warmed list \"%s\" has no program", sigs[i]);
            CHECK_AT(bs_gfx_base_builds() == before, __FILE__, __LINE__,
                     "warmed list \"%s\" was built again (round %d)", sigs[i], round + 1);
        }
    fprintf(stderr, "  %d lists warmed in %d calls; %d programs built after\n", n, calls,
            bs_gfx_base_builds() - built);
}

/* ---- Text: the face table (UR-3; text_t.c) ---------------------------------- */

static const char *titles[] = {"The Lord of the Rings: The Return of the King", "Everything Everywhere All at Once",
    "Spider-Man: Across the Spider-Verse", "Dune: Part Two", "Oppenheimer", "The Grand Budapest Hotel",
    "Blade Runner 2049", "Mad Max: Fury Road", "Parasite", "Interstellar", "The Shawshank Redemption", "Pulp Fiction",
    "Inception", "The Matrix", "Whiplash", "Arrival", "Her", "Moonlight", "Get Out", "La La Land", "Knives Out"};
static const char *overview =
    "A meek hobbit from the Shire and eight companions set out on a journey to destroy the powerful One Ring and save "
    "Middle-earth from the Dark Lord Sauron. Gandalf and Aragorn lead the World of Men against Sauron's army to draw "
    "his gaze from Frodo and Sam as they approach Mount Doom with the One Ring.";

/* About what Home draws (rail labels, an information area, two rows of
 * landscape cards with titles and lines, placeholders), after `extra`
 * other sizes ("Aa") from `first_extra` on, as a session's other screens
 * collect them. Returns the frame's CPU ms. */
static double home_frame(bs_text *t, int first_extra, int extra)
{
    int W = TW, H = TH;
    double t0 = now_ms();
    bs_gfx_begin(W, H, bs_view_fit(W, H), BS_COLOR_BG);
    for (int i = first_extra; i < first_extra + extra; i++) /* 41..80 px in each weight: none of Home's */
        bs_text_draw(t, (bs_font_weight)(i % 3), 41.0f + (float)(i / 3), 100, 100, "Aa", BS_COLOR_TEXT);
    const char *rail[] = {"Home", "Movies", "Series", "Search"};
    for (int i = 0; i < 4; i++)
        bs_text_draw(t, i ? BS_FONT_MEDIUM : BS_FONT_SEMIBOLD, 36, 120, 300 + 90.0f * (float)i, rail[i], BS_COLOR_TEXT);
    bs_text_draw_wrapped(t, BS_FONT_SEMIBOLD, 96, 300, 300, 900, 100, 2, BS_ALIGN_LEFT, titles[0], BS_COLOR_TEXT);
    bs_text_draw(t, BS_FONT_MEDIUM, 34, 300, 380, "2003 \xc2\xb7 3 h 21 min \xc2\xb7 Adventure, Fantasy \xc2\xb7 8.5",
                 BS_COLOR_TEXT);
    bs_text_draw_wrapped(t, BS_FONT_REGULAR, 32, 300, 440, 900, 44, 3, BS_ALIGN_LEFT, overview, BS_COLOR_TEXT_DIM);
    for (int row = 0; row < 2; row++) {
        bs_text_draw(t, BS_FONT_SEMIBOLD, 40, 300, 600 + 330.0f * (float)row, row ? "Next Up" : "Continue Watching",
                     BS_COLOR_TEXT);
        for (int c = 0; c < 4; c++) {
            float x = 300 + 440.0f * (float)c, y = 640 + 330.0f * (float)row;
            bs_text_draw_wrapped(t, BS_FONT_SEMIBOLD, 35.4f, x + 20, y + 50, 260, 38, 2, BS_ALIGN_LEFT,
                                 titles[1 + row * 4 + c], BS_COLOR_TEXT);
            bs_text_draw_wrapped(t, BS_FONT_MEDIUM, 22.4f, x + 20, y + 214, 380, 22, 1, BS_ALIGN_LEFT,
                                 "S2\xc2\xb7" "E5 \xc2\xb7 The One Where It Ends", BS_COLOR_TEXT);
        }
    }
    for (int c = 0; c < 7; c++) {
        bs_text_draw_wrapped(t, BS_FONT_MEDIUM, 27, 300 + 240.0f * (float)c, 1000, 190, 35, 4, BS_ALIGN_CENTER,
                             titles[9 + c], BS_COLOR_TEXT);
        bs_text_draw_wrapped(t, BS_FONT_REGULAR, 22, 300 + 240.0f * (float)c, 1060, 190, 28, 1, BS_ALIGN_CENTER, "2019",
                             BS_COLOR_TEXT_DIM);
    }
    bs_gfx_end();
    double cpu = now_ms() - t0;
    glFinish();
    return cpu;
}

/* The review's case: Home's faces and 23 other screens' sizes, steady, then
 * a frame that asks for one more size. That frame must not clear the atlas
 * or shape Home's strings again (it was 13 ms for a 33rd face). */
static void face_run(bs_text *t, int extra)
{
    home_frame(t, 0, 0);
    for (int i = 0; i < 20; i++)
        home_frame(t, 0, 0);
    for (int i = 0; i < 11; i++)
        home_frame(t, 0, extra);
}

static void case_text_one_more_face(void)
{
    bs_text *a = new_text(), *b = new_text();
    if (!a || !b)
        return;
    face_run(a, 23);
    face_run(b, 23);
    double steady = home_frame(b, 0, 23), more = home_frame(b, 0, 24);
    text_counts ca = text_done(a), cb = text_done(b);
    fprintf(stderr, "  frame CPU: steady %.2f ms, the frame that asks for one more face %.2f ms; "
                    "runs shaped for it %ld; atlas cleared %ld times\n",
            steady, more, cb.shaped - ca.shaped, cb.clears);
    CHECK_INT(cb.clears, 0);
    CHECK_AT(cb.shaped - ca.shaped <= 2, __FILE__, __LINE__, "the new face's frame shaped %ld runs, expected 1",
             cb.shaped - ca.shaped);
}

/* With the face table full, a screen that drops one size and asks for a
 * new one gives up only the least recently used face. */
static void case_text_full_table(void)
{
    bs_text *probe = new_text();
    if (!probe)
        return;
    home_frame(probe, 0, 0);
    long home = text_done(probe).faces;
    CHECK(home > 0 && home < BS_FACE_TABLE_MAX);
    int extra = BS_FACE_TABLE_MAX - (int)home; /* the table exactly full */
    if (home <= 0 || extra > 120) {
        fprintf(stderr, "  BS_FACE_TABLE_MAX %d is more than this case's 120 extra sizes: widen home_frame's range\n",
                BS_FACE_TABLE_MAX);
        CHECK(false);
        return;
    }
    bs_text *a = new_text(), *b = new_text();
    for (int i = 0; i < 3; i++)
        home_frame(a, 0, extra), home_frame(b, 0, extra);
    home_frame(b, 1, extra); /* the next screen: one size gone, one new */
    text_counts ca = text_done(a), cb = text_done(b);
    fprintf(stderr, "  %ld faces on Home, table of %d full; the next screen's frame: %ld faces dropped, "
                    "%ld runs shaped, atlas cleared %ld times\n",
            home, BS_FACE_TABLE_MAX, cb.evicted, cb.shaped - ca.shaped, cb.clears);
    CHECK_INT(cb.clears, 0);
    CHECK_INT(cb.evicted, 1);
    CHECK_AT(cb.shaped - ca.shaped <= 2, __FILE__, __LINE__, "the next screen's frame shaped %ld runs, expected 1",
             cb.shaped - ca.shaped);
}

/* ---- textures.c: scheduling (UR-9, UR-4; tex_t.c) --------------------------- */

static void tex_begin(bs_textures *tc, double budget)
{
    bs_textures_set_framebuffer(tc, 1920, 1080);
    bs_textures_begin_frame(tc, now_ms(), budget);
}

static void tex_end(bs_textures *tc)
{
    bs_textures_end_frame(tc);
    glFinish(); /* the swap */
}

/* Home: the focused row prefetches X (off screen to its right); a row below
 * shows X. Returns the frame X first had art in, or -1. */
static int home_duplicate(bool prefetch_first)
{
    bs_textures *tc = new_textures();
    int a_at = -1, x_at = -1;
    for (int f = 0; f < 300 && (a_at < 0 || x_at < 0); f++) {
        tex_begin(tc, BS_UPLOAD_BUDGET_IDLE_MS);
        if (prefetch_first) {
            /* row 1 (drawn first): its card in view, then its prefetch window */
            bs_textures_ask(tc, "A", BS_ART_LANDSCAPE);
            if (bs_textures_get_card(tc, "A", BS_ART_LANDSCAPE) && a_at < 0)
                a_at = f;
            bs_textures_prefetch(tc, "X", BS_ART_LANDSCAPE);
            /* row 2: X in view */
            bs_textures_ask(tc, "X", BS_ART_LANDSCAPE);
            if (bs_textures_get_card(tc, "X", BS_ART_LANDSCAPE) && x_at < 0)
                x_at = f;
        } else {
            bs_textures_ask(tc, "X", BS_ART_LANDSCAPE);
            if (bs_textures_get_card(tc, "X", BS_ART_LANDSCAPE) && x_at < 0)
                x_at = f;
            bs_textures_ask(tc, "A", BS_ART_LANDSCAPE);
            if (bs_textures_get_card(tc, "A", BS_ART_LANDSCAPE) && a_at < 0)
                a_at = f;
            bs_textures_prefetch(tc, "X", BS_ART_LANDSCAPE);
        }
        tex_end(tc);
        usleep(8000);
    }
    fprintf(stderr, "  A drawn with art from frame %d, X from frame %d (of at most 300; -1 = never)\n", a_at, x_at);
    bs_textures_destroy(tc);
    CHECK(a_at >= 0);
    return x_at;
}

static void case_home_shown_first(void) { CHECK(home_duplicate(false) >= 0); }
static void case_home_prefetched_first(void) { CHECK(home_duplicate(true) >= 0); }

/* At the resident cap: a decoded prefetch whose room a visible upload took,
 * then no more frames. The loop pumps while uploads are pending; with
 * nothing that can progress it must stop (UR-4, fixed by D-loop step 4).
 * pump_idle_card_shown checks the same run's card D, which came on screen
 * at the cap: it used to never load (UR-19, found while clearing UR-4; D
 * stayed wanted, never handed to a loader, while the posters asked again
 * were decoded and dropped). Fixed by bs_texsched_visible_order: a card
 * drawn without its art goes to the loaders first. */
static int pump_idle_d_at = -2; /* -2: not run yet */
static void case_pump_idle(void)
{
    bs_textures *tc = new_textures();
    size_t a = bs_fit_texture_bytes(240, 360, true);
    size_t cap = bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, 1920, 1080, 2.0);
    int K = (int)(cap / a) - 1; /* resident posters: room for one more, not two */
    char h[32];
    int loaded = 0, frames = 0;
    while (loaded < K && frames < 5000) {
        int n = K - loaded < 20 ? K - loaded : 20, ready = 0;
        tex_begin(tc, 50.0);
        for (int i = 0; i < n; i++) {
            snprintf(h, sizeof h, "p%d", loaded + i);
            ready += bs_textures_get(tc, h, BS_ART_CARD) != NULL;
        }
        for (int i = 0; i < 4; i++) {
            snprintf(h, sizeof h, "p%d", i);
            bs_textures_get(tc, h, BS_ART_CARD);
        }
        tex_end(tc);
        frames++;
        if (ready == n)
            loaded += n;
        else
            usleep(2000);
    }
    CHECK_INT(loaded, K);
#define VIEW()                                                                                                         \
    for (int i = 0; i < K; i++) {                                                                                      \
        snprintf(h, sizeof h, "p%d", i);                                                                               \
        bs_textures_ask(tc, h, BS_ART_CARD);                                                                           \
    }
    /* all K stay wanted for the frames below: nothing is "old" */
    for (int f = 0; f < 3; f++) {
        tex_begin(tc, 3.0);
        VIEW();
        tex_end(tc);
    }
    /* frame f: everything in view is ready; a prefetch starts (there is room for one) */
    tex_begin(tc, 3.0);
    VIEW();
    bs_textures_prefetch(tc, "P", BS_ART_CARD);
    tex_end(tc);
    /* frame f+1: a new card comes into view while P is still decoding */
    tex_begin(tc, 3.0);
    VIEW();
    bs_textures_get(tc, "D", BS_ART_CARD);
    bs_textures_prefetch(tc, "P", BS_ART_CARD);
    tex_end(tc);
    usleep(100000);
    /* the frames while D uploads and fades in (0.5 s) */
    int d_at = -1;
    for (int f = 0; f < 30; f++) {
        tex_begin(tc, 3.0);
        VIEW();
        if (bs_textures_get(tc, "D", BS_ART_CARD) && d_at < 0)
            d_at = f;
        bs_textures_prefetch(tc, "P", BS_ART_CARD);
        tex_end(tc);
        usleep(16000);
    }
#undef VIEW
    /* nothing moves any more: the loop pumps while uploads are pending (loop.c), here for at most 1 s */
    int pumps = 0;
    double t0 = now_ms();
    while (bs_textures_uploads_pending(tc) && now_ms() - t0 < 1000) {
        bs_textures_pump(tc, now_ms(), BS_UPLOAD_BUDGET_IDLE_MS);
        pumps++;
        usleep((useconds_t)(BS_UPLOAD_PUMP_MS * 1000));
    }
    bool pending = bs_textures_uploads_pending(tc);
    fprintf(stderr, "  at the cap (%d posters, %.0f MB, %d frames to load): D ready at frame %d; then idle: %d pumps in "
                    "%.1f s, uploads still pending: %s\n",
            K, (double)cap / 1048576.0, frames, d_at, pumps, (now_ms() - t0) / 1000, pending ? "yes" : "no");
    pump_idle_d_at = d_at;
    CHECK_AT(!pending, __FILE__, __LINE__, "uploads still pending after 1 s of pumps (the loop wakes every %.0f ms)",
             BS_UPLOAD_PUMP_MS);
    bs_textures_destroy(tc);
}

/* Backdrops resident at 1080p with room for one more, not two; a
 * prefetched backdrop "P" starts loading (there is room), then a card
 * coming on screen ("D") takes the room: prefetched art doesn't take the
 * cap's last room, so P, decoded, waits (UR-4's scenario, with backdrops).
 * `also` (or NULL) is asked on screen in the last frame too. Returns the
 * cache; *n is how many backdrops are resident besides D. */
static void full_frame(bs_textures *tc, int n, bool d, const char *also)
{
    char h[32];
    tex_begin(tc, 3.0);
    for (int i = 0; i < n; i++) {
        snprintf(h, sizeof h, "backdrop%d", i);
        bs_textures_get(tc, h, BS_ART_BACKDROP);
    }
    if (d)
        bs_textures_get(tc, "D", BS_ART_BACKDROP);
    bs_textures_prefetch(tc, "P", BS_ART_BACKDROP);
    if (also)
        bs_textures_get(tc, also, BS_ART_BACKDROP);
    tex_end(tc);
}

static bs_textures *full_with_a_waiting_prefetch(int *n)
{
    bs_textures *tc = new_textures();
    size_t cap = bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, 1920, 1080, 2.0);
    int k = (int)(cap / bs_fit_texture_bytes(BS_ART_BACKDROP_W, BS_ART_BACKDROP_H, false)) - 1;
    char h[32];
    int ready = 0;
    double t0 = now_ms();
    while (ready < k && now_ms() - t0 < 5000) {
        tex_begin(tc, 50.0);
        ready = 0;
        for (int i = 0; i < k; i++) {
            snprintf(h, sizeof h, "backdrop%d", i);
            ready += bs_textures_get(tc, h, BS_ART_BACKDROP) != NULL;
        }
        tex_end(tc);
        usleep(2000);
    }
    CHECK_INT(ready, k);
    full_frame(tc, k, false, NULL); /* P starts: there is room */
    full_frame(tc, k, true, NULL);  /* D comes on screen while P decodes */
    usleep(100000);
    for (int f = 0; f < 8; f++) { /* D goes up; P waits */
        full_frame(tc, k, true, NULL);
        usleep(16000);
    }
    *n = k;
    return tc;
}

/* Pumps (as the loop does, at most `max`) until uploads stop counting as
 * pending; how many it took, or -1. */
/* Pumps until uploads stop being pending: the number of pumps it took, or
 * -1 if still pending after `max` pumps and 2 s. Time as well as a count:
 * under the sanitizers on a loaded box, loads the case started can still be
 * finishing after 10 pumps 2 ms apart (one run failed so), and each result
 * is progress, not a pump that could do nothing. */
static int pumps_until_idle(bs_textures *tc, int max)
{
    double t0 = now_ms();
    for (int i = 1; i <= max || now_ms() - t0 < 2000; i++) {
        bs_textures_pump(tc, now_ms(), BS_UPLOAD_BUDGET_IDLE_MS);
        if (!bs_textures_uploads_pending(tc))
            return i;
        usleep(2000);
    }
    return -1;
}

static void case_prefetch_over_cap_stops_the_pump_until_a_frame(void)
{
    int k;
    bs_textures *tc = full_with_a_waiting_prefetch(&k);
    /* The pump takes P's result (progress), then can do nothing more. */
    int pumps = pumps_until_idle(tc, 10);
    fprintf(stderr, "  %d backdrops resident; P decoded and waiting: uploads no longer pending after %d pumps\n", k,
            pumps);
    CHECK(pumps > 0 && pumps <= 3);
    /* A frame: P can be looked at again, so it is pending again. */
    tex_begin(tc, 3.0);
    CHECK(bs_textures_uploads_pending(tc));
    tex_end(tc);
    /* Frames that show P: it goes up. */
    char h[32];
    const bs_texture *p = NULL;
    double t0 = now_ms();
    while (!p && now_ms() - t0 < 2000) {
        tex_begin(tc, 3.0);
        for (int i = 1; i < k; i++) { /* backdrop0 off screen: room for P */
            snprintf(h, sizeof h, "backdrop%d", i);
            bs_textures_get(tc, h, BS_ART_BACKDROP);
        }
        p = bs_textures_get(tc, "P", BS_ART_BACKDROP);
        tex_end(tc);
        usleep(4000);
    }
    CHECK(p != NULL);
    bs_textures_destroy(tc);
}

static void case_a_finished_load_restarts_the_pump(void)
{
    int k;
    bs_textures *tc = full_with_a_waiting_prefetch(&k);
    rgl_hold(true);
    full_frame(tc, k, true, "held-E"); /* a card whose read is slow comes on screen */
    double t0 = now_ms();
    while (rgl_held_reads() < 1 && now_ms() - t0 < 2000)
        usleep(1000);
    CHECK_INT(rgl_held_reads(), 1);
    CHECK(pumps_until_idle(tc, 10) > 0); /* blocked, with E's read still out */
    rgl_hold(false);
    t0 = now_ms();
    while (!bs_textures_uploads_pending(tc) && now_ms() - t0 < 2000)
        usleep(1000);
    CHECK(bs_textures_uploads_pending(tc)); /* its result: the pump has something to take */
    CHECK(pumps_until_idle(tc, 10) > 0);    /* and stops again once it has */
    bs_textures_destroy(tc);
}

static void case_pump_idle_card_shown(void)
{
    if (pump_idle_d_at == -2)
        case_pump_idle();
    CHECK(pump_idle_d_at >= 0);
}

/* ---- textures.c: art in flight when the framebuffer grows (UR-5; fb_t.c) ---- */

static void case_fb_grows(void)
{
    bs_textures *tc = new_textures();
    int w_inflight = 0, w_later = 0;
    for (int f = 0; f < 120; f++) {
        /* a window of 1280x720 for the first frame, then fullscreen 3840x2160 */
        bs_textures_set_framebuffer(tc, f == 0 ? 1280 : 3840, f == 0 ? 720 : 2160);
        bs_textures_begin_frame(tc, now_ms(), 3.0);
        const bs_texture *t = bs_textures_get(tc, "first-frame-poster", BS_ART_CARD);
        if (t)
            w_inflight = t->w;
        if (f >= 5) {
            t = bs_textures_get(tc, "asked-after", BS_ART_CARD);
            if (t)
                w_later = t->w;
        }
        bs_textures_end_frame(tc);
        glFinish();
        usleep(8000);
    }
    fprintf(stderr, "  after 120 frames at 3840x2160: the poster whose load started at 1280x720 is %d px wide; one "
                    "asked for later is %d px\n",
            w_inflight, w_later);
    CHECK(w_later > 0);
    CHECK_INT(w_inflight, w_later);
    bs_textures_destroy(tc);
}

/* Whether the upload thread cases can run: without
 * EGL_KHR_surfaceless_context textures.c falls back to loop uploads, so
 * they say they are skipped instead of passing on the loop (Codex R2T-4). */
static bool upload_thread_possible(void)
{
    if (rgl_upload_thread_possible())
        return true;
    fprintf(stderr, "  skipped: this EGL display has no EGL_KHR_surfaceless_context, so no upload thread\n");
    return false;
}

/* After a cache made with the upload thread: its context was made current
 * (the thread ran), not a fallback to loop uploads. */
static void check_thread_ran(int contexts_before)
{
    int made = atomic_load(&rgl_thread_contexts) - contexts_before;
    CHECK_AT(made > 0, __FILE__, __LINE__, "no upload context made current: the cache fell back to loop uploads");
}

/* The same with the upload thread (Linux's default): its finished uploads
 * come back as textures. */
static void case_fb_grows_thread(void)
{
    if (!upload_thread_possible())
        return;
    int before = atomic_load(&rgl_thread_contexts);
    rgl_upload_contexts = true;
    case_fb_grows();
    rgl_upload_contexts = false;
    check_thread_ran(before);
}

/* The rest of UR-5 (Codex UG04), on the loop-upload path: the art's load
 * is back and its upload has begun at 1280x720 when the framebuffer grows.
 * A backdrop with a 1 ms budget is part way up (tc->cur); a poster with a
 * 50 ms budget goes up whole and waits on that frame's fence. Either way it is neither E_READY nor
 * E_DECODED, which set_framebuffer refits, and it must still end at the
 * new size. */
static void fb_grows_uploading(bs_art_variant v, double budget)
{
    bs_textures *tc = new_textures();
    bs_textures_set_framebuffer(tc, 1280, 720);
    bs_textures_begin_frame(tc, now_ms(), 3.0);
    CHECK(bs_textures_get(tc, "in-flight", v) == NULL);
    bs_textures_end_frame(tc);
    glFinish();
    /* the load comes back (no frame takes it yet) */
    double t0 = now_ms();
    while (!bs_textures_uploads_pending(tc) && now_ms() - t0 < 2000)
        usleep(2000);
    CHECK(bs_textures_uploads_pending(tc));
    /* the frame that starts its upload, still at 1280x720 */
    bs_textures_begin_frame(tc, now_ms(), budget);
    CHECK(bs_textures_get(tc, "in-flight", v) == NULL);
    bs_textures_end_frame(tc);
    glFinish();
    int w = 0, w_later = 0;
    for (int f = 0; f < 120; f++) {
        bs_textures_set_framebuffer(tc, 3840, 2160);
        bs_textures_begin_frame(tc, now_ms(), 3.0);
        const bs_texture *t = bs_textures_get(tc, "in-flight", v);
        if (t)
            w = t->w;
        t = bs_textures_get(tc, "asked-at-3840", v);
        if (t)
            w_later = t->w;
        bs_textures_end_frame(tc);
        glFinish();
        usleep(8000);
    }
    fprintf(stderr, "  budget %.0f ms: the art whose upload began at 1280x720 is %d px wide after 120 frames at "
                    "3840x2160; one asked for at 3840x2160 is %d px\n",
            budget, w, w_later);
    CHECK(w_later > 0);
    CHECK_INT(w, w_later);
    bs_textures_destroy(tc);
}

static void case_fb_grows_uploading(void) { fb_grows_uploading(BS_ART_BACKDROP, 1.0); }
static void case_fb_grows_fenced(void) { fb_grows_uploading(BS_ART_CARD, 50.0); }

/* ---- textures.c: completions that leave visible art unfinished (Codex R2T-1) - */

/* The idle loop after a frame: it pumps while uploads are pending and
 * otherwise sleeps (a finished load wakes it), here for `ms`. Whether a
 * pump said a frame is due. */
static bool idle_pumps_ask_for_a_frame(bs_textures *tc, double ms)
{
    double t0 = now_ms();
    while (now_ms() - t0 < ms) {
        if (bs_textures_uploads_pending(tc) && bs_textures_pump(tc, now_ms(), BS_UPLOAD_BUDGET_IDLE_MS))
            return true;
        usleep(2000);
    }
    return false;
}

/* Frames at 3840x2160 drawing h until its art is there: its width, or 0. */
static int frames_until_drawn(bs_textures *tc, const char *h)
{
    for (int f = 0; f < 200; f++) {
        bs_textures_set_framebuffer(tc, 3840, 2160);
        bs_textures_begin_frame(tc, now_ms(), 50.0);
        const bs_texture *t = bs_textures_get(tc, h, BS_ART_CARD);
        bs_textures_end_frame(tc);
        glFinish();
        if (t)
            return t->w;
        usleep(4000);
    }
    return 0;
}

/* A poster uploading on the loop at 1280x720 (whole, waiting on its
 * fence) when the framebuffer grows: the grow frame saw it in flight, then
 * a pump retires it as too small and it goes back to E_WANTED. Only a
 * frame dispatches it, so that pump must ask for one. */
static void case_too_small_upload_asks_for_a_frame(void)
{
    bs_textures *tc = new_textures();
    bs_textures_set_framebuffer(tc, 1280, 720);
    bs_textures_begin_frame(tc, now_ms(), 3.0);
    bs_textures_get(tc, "strand-upload", BS_ART_CARD);
    bs_textures_end_frame(tc);
    glFinish();
    double t0 = now_ms();
    while (!bs_textures_uploads_pending(tc) && now_ms() - t0 < 2000)
        usleep(2000);
    bs_textures_begin_frame(tc, now_ms(), 50.0); /* its upload, still at 1280x720 */
    CHECK(bs_textures_get(tc, "strand-upload", BS_ART_CARD) == NULL);
    bs_textures_end_frame(tc);
    bs_textures_set_framebuffer(tc, 3840, 2160); /* as the grow frame does, its fence not seen yet */
    glFinish();
    bool asked = idle_pumps_ask_for_a_frame(tc, 500);
    int w = asked ? frames_until_drawn(tc, "strand-upload") : 0;
    fprintf(stderr, "  retired too small while idle: a pump asked for a frame: %s; then %d px wide\n",
            asked ? "yes" : "no", w);
    CHECK(asked);
    CHECK(w > 160);
    bs_textures_destroy(tc);
}

/* A load dispatched at 1280x720 whose read is slow comes back after the
 * framebuffer grew (decoded on the loop path, uploaded on the upload
 * thread): too small, back to E_WANTED in the pump. */
static void too_small_load_asks_for_a_frame(bool thread)
{
    rgl_upload_contexts = thread;
    bs_textures *tc = new_textures();
    rgl_upload_contexts = false;
    rgl_hold(true);
    bs_textures_set_framebuffer(tc, 1280, 720);
    bs_textures_begin_frame(tc, now_ms(), 3.0);
    bs_textures_get(tc, "held-strand-load", BS_ART_CARD);
    bs_textures_end_frame(tc);
    glFinish();
    double t0 = now_ms();
    while (rgl_held_reads() < 1 && now_ms() - t0 < 2000)
        usleep(1000);
    CHECK_INT(rgl_held_reads(), 1);
    bs_textures_set_framebuffer(tc, 3840, 2160); /* the grow frame saw it queued */
    rgl_hold(false);
    bool asked = idle_pumps_ask_for_a_frame(tc, 1000);
    int w = asked ? frames_until_drawn(tc, "held-strand-load") : 0;
    fprintf(stderr, "  %s: a load back too small while idle: a pump asked for a frame: %s; then %d px wide\n",
            thread ? "upload thread" : "loop uploads", asked ? "yes" : "no", w);
    CHECK(asked);
    CHECK(w > 160);
    bs_textures_destroy(tc);
}

static void case_too_small_load_asks_for_a_frame(void) { too_small_load_asks_for_a_frame(false); }
static void case_too_small_load_asks_for_a_frame_thread(void)
{
    if (!upload_thread_possible())
        return;
    int before = atomic_load(&rgl_thread_contexts);
    too_small_load_asks_for_a_frame(true);
    check_thread_ran(before);
}

/* Seven posters on screen in one frame: six with no file take the six
 * loader places, the seventh waits as E_WANTED. The six come back
 * missing while idle, which frees the places, so a pump asks for a frame;
 * that frame dispatches the seventh, and its art comes. */
static void case_missing_loads_free_places_for_a_frame(void)
{
    bs_textures *tc = new_textures();
    char h[32];
    tex_begin(tc, 3.0);
    for (int i = 0; i < BS_TEXSCHED_MAX_QUEUED; i++) {
        snprintf(h, sizeof h, "missing-place%d", i);
        bs_textures_get(tc, h, BS_ART_CARD);
    }
    bs_textures_get(tc, "seventh", BS_ART_CARD);
    tex_end(tc);
    bool asked = idle_pumps_ask_for_a_frame(tc, 500);
    const bs_texture *t = NULL;
    for (int f = 0; asked && !t && f < 200; f++) {
        tex_begin(tc, 50.0);
        for (int i = 0; i < BS_TEXSCHED_MAX_QUEUED; i++) {
            snprintf(h, sizeof h, "missing-place%d", i);
            bs_textures_get(tc, h, BS_ART_CARD);
        }
        t = bs_textures_get(tc, "seventh", BS_ART_CARD);
        tex_end(tc);
        usleep(4000);
    }
    fprintf(stderr, "  six missing ahead of a poster: a pump asked for a frame: %s; the poster drawn: %s\n",
            asked ? "yes" : "no", t ? "yes" : "no");
    CHECK(asked);
    CHECK(t != NULL);
    bs_textures_destroy(tc);
}

/* At 3840x2160 (a fixed margin, which cancels no queued load): six slow
 * loads from the screen before fill the loader places, then the next
 * screen draws only a poster that is in the Artwork Store but not
 * resident, so it stays E_WANTED. The six finish while idle, none of them
 * drawn last frame; the places they free must still bring a frame, which
 * dispatches the poster (Codex R3U-1). */
static void offscreen_loads_free_places_for_a_frame(bool thread)
{
    rgl_upload_contexts = thread;
    bs_textures *tc = new_textures();
    rgl_upload_contexts = false;
    rgl_hold(true);
    char h[32];
    bs_textures_set_framebuffer(tc, 3840, 2160);
    bs_textures_begin_frame(tc, now_ms(), 3.0);
    for (int i = 0; i < BS_TEXSCHED_MAX_QUEUED; i++) {
        snprintf(h, sizeof h, "held-before%d", i);
        bs_textures_get(tc, h, BS_ART_CARD);
    }
    bs_textures_end_frame(tc);
    glFinish();
    double t0 = now_ms();
    while (rgl_held_reads() < 1 && now_ms() - t0 < 2000)
        usleep(1000);
    CHECK(rgl_held_reads() >= 1);
    bs_textures_begin_frame(tc, now_ms(), 3.0); /* the next screen */
    CHECK(bs_textures_get(tc, "next-screen", BS_ART_CARD) == NULL);
    bs_textures_end_frame(tc);
    glFinish();
    rgl_hold(false);
    bool asked = idle_pumps_ask_for_a_frame(tc, 1000);
    int w = asked ? frames_until_drawn(tc, "next-screen") : 0;
    fprintf(stderr, "  %s: six offscreen loads ahead of a visible poster: a pump asked for a frame: %s; then %d px "
                    "wide\n",
            thread ? "upload thread" : "loop uploads", asked ? "yes" : "no", w);
    CHECK(asked);
    CHECK(w > 160);
    bs_textures_destroy(tc);
}

static void case_offscreen_loads_free_places_for_a_frame(void) { offscreen_loads_free_places_for_a_frame(false); }
static void case_offscreen_loads_free_places_for_a_frame_thread(void)
{
    if (!upload_thread_possible())
        return;
    int before = atomic_load(&rgl_thread_contexts);
    offscreen_loads_free_places_for_a_frame(true);
    check_thread_ran(before);
}

/* The same six offscreen loads with nothing visible waiting: they finish
 * while idle and ask for no frame (ADR 4: no wake without demand). */
static void case_offscreen_loads_alone_ask_for_no_frame(void)
{
    bs_textures *tc = new_textures();
    rgl_hold(true);
    char h[32];
    bs_textures_set_framebuffer(tc, 3840, 2160);
    bs_textures_begin_frame(tc, now_ms(), 3.0);
    for (int i = 0; i < BS_TEXSCHED_MAX_QUEUED; i++) {
        snprintf(h, sizeof h, "held-alone%d", i);
        bs_textures_get(tc, h, BS_ART_CARD);
    }
    bs_textures_end_frame(tc);
    glFinish();
    double t0 = now_ms();
    while (rgl_held_reads() < 1 && now_ms() - t0 < 2000)
        usleep(1000);
    bs_textures_begin_frame(tc, now_ms(), 3.0); /* a screen with no art */
    bs_textures_end_frame(tc);
    glFinish();
    rgl_hold(false);
    bool asked = idle_pumps_ask_for_a_frame(tc, 500);
    fprintf(stderr, "  six offscreen loads, nothing visible waiting: a pump asked for a frame: %s\n",
            asked ? "yes" : "no");
    CHECK(!asked);
    bs_textures_destroy(tc);
}

/* ---- textures.c: Search's posters apart from the grids' (UR-15) ---------- */

/* One handle drawn as a grid poster and as a Search result at 1080p: two
 * entries, each at its own size (240x360 and 300x450 from the 480x720
 * file), and while Search's own loads it draws the grids' copy, then its
 * own without a second fade-in. */
static void case_search_poster_own_entry(void)
{
    bs_textures *tc = new_textures();
    int grid_w = 0, grid_h = 0;
    for (int f = 0; f < 200 && !grid_w; f++) {
        tex_begin(tc, 50.0);
        const bs_texture *t = bs_textures_get_card(tc, "both", BS_ART_CARD); /* the grid */
        if (t)
            grid_w = t->w, grid_h = t->h;
        tex_end(tc);
        usleep(2000);
    }
    /* Search asks for the same handle: the grids' copy at once, then its own. */
    int first_w = 0, search_w = 0, search_h = 0, borrowed_frames = 0;
    double own_ready = -1;
    for (int f = 0; f < 200 && !search_w; f++) {
        tex_begin(tc, 50.0);
        bs_textures_get_card(tc, "both", BS_ART_CARD); /* the grid stays under Search */
        const bs_texture *t = bs_textures_get_card_fit(tc, "both", BS_ART_CARD, BS_FIT_SEARCH_CARD);
        if (t && !first_w)
            first_w = t->w;
        if (t && t->w == grid_w)
            borrowed_frames++;
        else if (t)
            search_w = t->w, search_h = t->h, own_ready = t->ready_ms;
        tex_end(tc);
        usleep(2000);
    }
    /* The grid's entry is still its own size. */
    tex_begin(tc, 50.0);
    const bs_texture *g = bs_textures_get_card(tc, "both", BS_ART_CARD);
    int grid_after = g ? g->w : 0;
    tex_end(tc);
    fprintf(stderr, "  grid %dx%d, Search %dx%d (the grids' copy drawn for %d frames first), the grid's after %d\n",
            grid_w, grid_h, search_w, search_h, borrowed_frames, grid_after);
    CHECK_INT(grid_w, 240);
    CHECK_INT(grid_h, 360);
    CHECK_INT(search_w, 300);
    CHECK_INT(search_h, 450);
    CHECK_INT(first_w, 240); /* no placeholder: the grids' copy */
    CHECK(own_ready <= 0);   /* already faded in: no second fade */
    CHECK_INT(grid_after, 240);
    bs_textures_destroy(tc);
}

/* ---- program_cache.c: a killed write's temp files (DC-16) ------------------ */

static uint64_t no_sources(uint64_t driver) { return driver; }

static void write_file(const char *path)
{
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (f) {
        fputs("partial", f);
        fclose(f);
    }
}

/* As the folder's owner, the program cache's once-a-run prune deletes the
 * temp files a killed save left (older than BS_OSFILE_TEMP_STALE_S) and
 * keeps a fresh one, which a live save may own. */
static void case_program_cache_sweeps_temps(void)
{
    const char *tmp = getenv("TMPDIR");
    char *root = NULL;
    if (asprintf(&root, "%s/rgl-pc-XXXXXX", tmp && tmp[0] ? tmp : "/tmp") < 0 || !mkdtemp(root)) {
        CHECK(false);
        free(root);
        return;
    }
    bs_program_cache_open(root, no_sources);
    if (!bs_program_cache_on()) {
        fprintf(stderr, "  the driver keeps no program binaries: nothing to prune\n");
        rmdir(root);
        free(root);
        return;
    }
    char *stale = NULL, *fresh = NULL, *dir = NULL;
    CHECK(asprintf(&dir, "%s/gl", root) > 0);
    CHECK(asprintf(&stale, "%s/0-1.bin.tmp-123-4", dir) > 0);
    CHECK(asprintf(&fresh, "%s/0-2.bin.tmp-456-0", dir) > 0);
    write_file(stale);
    write_file(fresh);
    struct timeval old[2];
    gettimeofday(&old[0], NULL);
    old[0].tv_sec -= 2 * 3600;
    old[1] = old[0];
    CHECK(utimes(stale, old) == 0);
    CHECK(bs_program_cache_prune_once());
    struct stat st;
    CHECK(stat(stale, &st) != 0);
    CHECK(stat(fresh, &st) == 0);
    CHECK(!bs_program_cache_prune_once()); /* once a run */
    bs_program_cache_close();
    unlink(fresh);
    rmdir(dir);
    rmdir(root);
    free(stale);
    free(fresh);
    free(dir);
    free(root);
}

/* ---- textures.c: a file that won't decode vs no file (UR-13) ---------------- */

/* No file is hurried; a file that won't decode is logged once and made
 * again (bs_artwork_remake), not hurried: hurrying finds it on file. */

static void case_bad_file(void)
{
    bs_textures *tc = new_textures();
    bs_textures_set_artwork(tc, (bs_artwork *)tc); /* any non-NULL: the stub counts */
    int hurried[2] = {atomic_load(&rgl_hurries[0]), atomic_load(&rgl_hurries[1])}, remakes = atomic_load(&rgl_remakes);
    int lines = atomic_load(&bad_lines);
    bool bad_drawn = false, missing_drawn = false;
    double t0 = now_ms();
    for (int f = 0; now_ms() - t0 < 1300; f++) {
        if (f == 20) { /* the pipeline says it wrote both: they load again */
            bs_textures_art_ready(tc, "bad-poster");
            bs_textures_art_ready(tc, "missing-poster");
        }
        tex_begin(tc, BS_UPLOAD_BUDGET_IDLE_MS);
        bad_drawn |= bs_textures_get(tc, "bad-poster", BS_ART_CARD) != NULL;
        missing_drawn |= bs_textures_get(tc, "missing-poster", BS_ART_CARD) != NULL;
        tex_end(tc);
        usleep(16000);
    }
    bs_textures_destroy(tc);
    int missing_n = atomic_load(&rgl_hurries[0]) - hurried[0], bad_n = atomic_load(&rgl_hurries[1]) - hurried[1];
    remakes = atomic_load(&rgl_remakes) - remakes;
    lines = atomic_load(&bad_lines) - lines;
    fprintf(stderr, "  1.3 s on screen, loaded twice: no file hurried %d times, the bad file %d times and remade %d "
                    "times; the bad file logged %d times\n",
            missing_n, bad_n, remakes, lines);
    CHECK(!bad_drawn && !missing_drawn);
    CHECK(missing_n >= 2); /* at once, and again a second later */
    CHECK_INT(bad_n, 0);
    CHECK(remakes >= 1); /* the pipeline makes it once a run, however often asked */
    CHECK_INT(lines, 1);
}

/* ---- textures.c: art that becomes ready asks for a frame (D-loop step 3) ---- */

/* `n` frames that ask for `h` (drawn, or prefetched), long enough for its
 * load to come back and find no file. */
static void frames_asking(bs_textures *tc, const char *h, bool drawn, int n)
{
    for (int f = 0; f < n; f++) {
        tex_begin(tc, BS_UPLOAD_BUDGET_IDLE_MS);
        if (drawn)
            bs_textures_get(tc, h, BS_ART_CARD);
        else
            bs_textures_prefetch(tc, h, BS_ART_CARD);
        tex_end(tc);
        usleep(10000);
    }
}

static void case_art_ready_drawn_or_prefetched_asks_for_a_frame(void)
{
    bs_textures *tc = new_textures();
    frames_asking(tc, "missing-drawn", true, 20);
    CHECK(bs_textures_art_ready(tc, "missing-drawn"));
    CHECK(!bs_textures_art_ready(tc, "missing-drawn")); /* already looked for again: nothing changed */
    frames_asking(tc, "missing-prefetched", false, 20);
    CHECK(bs_textures_art_ready(tc, "missing-prefetched"));
    bs_textures_destroy(tc);
}

static void case_art_ready_unknown_or_stale_asks_for_none(void)
{
    bs_textures *tc = new_textures();
    CHECK(!bs_textures_art_ready(tc, "never-asked"));
    frames_asking(tc, "missing-stale", true, 20);
    tex_begin(tc, BS_UPLOAD_BUDGET_IDLE_MS); /* a frame that doesn't ask for it */
    tex_end(tc);
    CHECK(!bs_textures_art_ready(tc, "missing-stale"));
    CHECK(!bs_textures_art_ready(tc, "missing-stale")); /* and it changed: it is wanted again, not missing */
    bs_textures_destroy(tc);
}

/* The load in flight when its art is made finds no file: only a frame asks
 * for it again, so the pump says one is due. */
static bool no_file_while_made(bool asked_last)
{
    bs_textures *tc = new_textures();
    rgl_hold(true);
    tex_begin(tc, BS_UPLOAD_BUDGET_IDLE_MS);
    bs_textures_get(tc, "held-missing-card", BS_ART_CARD);
    tex_end(tc); /* dispatched: its read waits */
    double t0 = now_ms();
    while (rgl_held_reads() < 1 && now_ms() - t0 < 2000)
        usleep(1000);
    CHECK_INT(rgl_held_reads(), 1);
    CHECK(bs_textures_art_ready(tc, "held-missing-card")); /* queued, and drawn in the last frame */
    if (!asked_last) { /* a frame that doesn't ask for it */
        tex_begin(tc, BS_UPLOAD_BUDGET_IDLE_MS);
        tex_end(tc);
    }
    rgl_hold(false);
    t0 = now_ms();
    while (!bs_textures_uploads_pending(tc) && now_ms() - t0 < 2000)
        usleep(1000);
    bool shown = bs_textures_pump(tc, now_ms(), BS_UPLOAD_BUDGET_IDLE_MS);
    bs_textures_destroy(tc);
    return shown;
}

static void case_no_file_while_made_asks_for_a_frame_when_asked(void)
{
    CHECK(no_file_while_made(true));
    CHECK(!no_file_while_made(false));
}

/* ---- textures.c: the pool and the resident cap (UR-16) ---------------------- */

/* Bytes of the GL textures alive now that are w x h (any level count). */
static size_t live_bytes_of(int w, int h, int *count)
{
    size_t bytes = 0;
    *count = 0;
    for (GLuint id = 1; id < 4096; id++) {
        if (!glIsTexture(id))
            continue;
        GLint tw = 0, th = 0;
        glBindTexture(GL_TEXTURE_2D, id);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &tw);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &th);
        if (tw == w && th == h) {
            bytes += (size_t)w * (size_t)h * 4;
            (*count)++;
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return bytes;
}

/* 40 backdrops resident at 4K (a cap of 384 MB), then the framebuffer
 * shrinks to 1080p (192 MB): the evicted go to the pool, whose storage
 * stays on the GPU. */
static void case_pool_bytes(void)
{
    bs_textures *tc = new_textures();
    char h[32];
    int loaded = 0;
    for (int f = 0; f < 2000 && loaded < 40; f++) {
        bs_textures_set_framebuffer(tc, 3840, 2160);
        bs_textures_begin_frame(tc, now_ms(), 50.0);
        loaded = 0;
        for (int i = 0; i < 40; i++) {
            snprintf(h, sizeof h, "backdrop%d", i);
            loaded += bs_textures_get(tc, h, BS_ART_BACKDROP) != NULL;
        }
        tex_end(tc);
        usleep(2000);
    }
    for (int f = 0; f < 3; f++) { /* nothing asked for at 1080p: evicted down to its cap */
        tex_begin(tc, 50.0);
        tex_end(tc);
    }
    int n = 0;
    size_t bytes = live_bytes_of(BS_ART_BACKDROP_W, BS_ART_BACKDROP_H, &n);
    size_t cap = bs_fit_scale_cap((size_t)BS_TEXTURES_MAX_MB << 20, 1920, 1080, 2.0);
    fprintf(stderr, "  %d backdrops loaded; %d backdrop textures on the GPU, %.0f MB, against a resident cap of %.0f "
                    "MB\n",
            loaded, n, (double)bytes / 1048576.0, (double)cap / 1048576.0);
    CHECK_INT(loaded, 40);
    /* The pool may hold at most 24 MB at 1080p over the cap (textures.c's POOL_CAP_1080P). */
    CHECK_AT(bytes <= cap + (24u << 20), __FILE__, __LINE__, "%.0f MB of backdrops on the GPU, over the cap by %.0f MB",
             (double)bytes / 1048576.0, ((double)bytes - (double)cap) / 1048576.0);
    bs_textures_destroy(tc);
}

/* ---- textures.c: the guards that are no longer switches (ticket 154) ------- */

/* With the three switches the winbox session settled set to 0 (as an
 * old shell or a test script might still export them), the guards still
 * run: the staging ring made in the first frame, so the first cards'
 * storage is made after it; the covered screen's art kept across playback
 * however far over the cap; storage for the return made before the first
 * frame back. */
static void case_guards_without_switches(void)
{
    setenv("BIGSCREEN_EXP_STORAGE_WARMUP", "0", 1);
    setenv("BIGSCREEN_EXP_PIN_COVERED", "0", 1);
    setenv("BIGSCREEN_EXP_RETURN_STORAGE", "0", 1);
    bs_textures *tc = new_textures();
    int made_before = first_cards_made;
    tex_begin(tc, 50.0); /* the first frame: no art asked for yet */
    tex_end(tc);
    bs_textures_first_frame_shown(tc);
    int first_cards = first_cards_made - made_before;
    /* 30 backdrops on screen at 4K (a cap of 384 MB), then playback. */
    char h[32];
    int loaded = 0;
    for (int f = 0; f < 2000 && loaded < 30; f++) {
        bs_textures_set_framebuffer(tc, 3840, 2160);
        bs_textures_begin_frame(tc, now_ms(), 50.0);
        loaded = 0;
        for (int i = 0; i < 30; i++) {
            snprintf(h, sizeof h, "backdrop%d", i);
            loaded += bs_textures_get(tc, h, BS_ART_BACKDROP) != NULL;
        }
        tex_end(tc);
        usleep(2000);
    }
    bs_textures_cover(tc, true);
    for (int f = 0; f < 5; f++) { /* during the film: nothing asked for, the cap 192 MB (1080p) */
        tex_begin(tc, 50.0);
        tex_end(tc);
    }
    bs_textures_cover(tc, false);
    bs_textures_counts counts;
    bs_textures_read_counts(tc, &counts);
    bs_textures_set_framebuffer(tc, 3840, 2160);
    bs_textures_begin_frame(tc, now_ms(), 50.0);
    int kept = 0;
    for (int i = 0; i < 30; i++) {
        snprintf(h, sizeof h, "backdrop%d", i);
        kept += bs_textures_get(tc, h, BS_ART_BACKDROP) != NULL;
    }
    tex_end(tc);
    bs_textures_destroy(tc);
    unsetenv("BIGSCREEN_EXP_STORAGE_WARMUP");
    unsetenv("BIGSCREEN_EXP_PIN_COVERED");
    unsetenv("BIGSCREEN_EXP_RETURN_STORAGE");
    fprintf(stderr, "  with the three switches at 0: first cards' storage made %d times; %d of %d backdrops loaded, %d "
                    "still drawn in the first frame back; return storage %.2f ms (-1 = none)\n",
            first_cards, loaded, 30, kept, counts.return_storage_ms);
    CHECK_INT(first_cards, 1);
    CHECK_INT(loaded, 30);
    CHECK_INT(kept, 30);
    CHECK(counts.return_storage_ms >= 0);
}

/* ---- upload_loop.c alone: synthetic pixels, no loaders (D-textures 3b) ------- */

/* A w x h RGBA image whose every byte says where it is, with its mip chain
 * (as a loader makes it for loop uploads). */
static bs_texture_load synthetic_load(int w, int h)
{
    bs_texture_load l = {.io_slot = -1};
    l.pixels = bs_image_new(w, h, 4);
    for (size_t i = 0; i < (size_t)w * h * 4; i++)
        l.pixels.px[i] = (unsigned char)(i * 7 + i / 4093);
    l.levels = bs_image_add_mips(&l.pixels);
    l.mips = true;
    l.bytes = bs_image_mip_offset(w, h, l.levels);
    return l;
}

typedef struct uploader {
    bs_texture_pool *pool;
    bs_textures_stats *stats;
    bs_upload_loop *u;
} uploader;

static uploader uploader_new(void)
{
    uploader up = {.pool = bs_texture_pool_create(), .stats = bs_textures_stats_create()};
    up.u = bs_upload_loop_create(up.pool, up.stats);
    return up;
}

static void uploader_free(uploader *up)
{
    bs_upload_loop_destroy(up->u);
    bs_texture_pool_destroy(up->pool);
    bs_textures_stats_destroy(up->stats);
}

/* Starts l and copies it all, max_bytes a chunk, frame after frame (each
 * frame retired with glFinish first); returns the frames it took, -1 if it
 * didn't finish in 1000. */
static int upload_all(uploader *up, bs_texture_load *l, size_t max_bytes)
{
    double ms;
    bool no_ring;
    for (int f = 0; f < 1000; f++) {
        glFinish();
        int frames;
        bs_upload_loop_retire(up->u, 8, &frames);
        if (!bs_upload_loop_can_begin(up->u, &no_ring))
            return -1;
        bs_upload_loop_begin(up->u);
        if (f == 0)
            bs_upload_loop_start(up->u, l, 1, &ms);
        bs_upload_chunk r = BS_UPLOAD_MORE;
        bs_texture_load *done = NULL;
        for (int k = 0; k < 4 && r == BS_UPLOAD_MORE; k++)
            r = bs_upload_loop_chunk(up->u, max_bytes, &done);
        bs_upload_loop_end(up->u);
        if (r == BS_UPLOAD_LAST)
            return f + 1;
    }
    return -1;
}

static void case_every_row_of_every_level_arrives(void)
{
    uploader up = uploader_new();
    bs_texture_load l = synthetic_load(240, 360);
    int frames = upload_all(&up, &l, 32 * 1024);
    glFinish();
    int bad_levels = 0;
    unsigned char *back = malloc(240 * 360 * 4);
    glBindTexture(GL_TEXTURE_2D, l.tex.id);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    for (int lv = 0; lv < l.levels; lv++) {
        int w = 240 >> lv > 0 ? 240 >> lv : 1, h = 360 >> lv > 0 ? 360 >> lv : 1;
        glGetTexImage(GL_TEXTURE_2D, lv, GL_RGBA, GL_UNSIGNED_BYTE, back);
        bad_levels += memcmp(back, l.pixels.px + bs_image_mip_offset(240, 360, lv), (size_t)w * h * 4) != 0;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    free(back);
    fprintf(stderr, "  240x360 with %d levels, 32 KB chunks: %d frames; %d levels differ\n", l.levels, frames, bad_levels);
    CHECK(frames > 1);
    CHECK_INT(bad_levels, 0);
    GLuint id = l.tex.id;
    glDeleteTextures(1, &id);
    bs_image_free(&l.pixels);
    uploader_free(&up);
}

/* glClientWaitSync through libepoxy's pointer: a fence that hasn't
 * signalled yet, on any driver. */
static PFNGLCLIENTWAITSYNCPROC real_wait;
static GLenum GLAPIENTRY unsignalled_wait(GLsync s, GLbitfield flags, GLuint64 timeout)
{
    (void)s, (void)flags, (void)timeout;
    return GL_TIMEOUT_EXPIRED;
}

static void case_an_image_is_not_finished_before_its_fence(void)
{
    uploader up = uploader_new();
    bs_texture_load l = synthetic_load(64, 64);
    bool no_ring;
    double ms;
    CHECK(bs_upload_loop_can_begin(up.u, &no_ring));
    bs_upload_loop_begin(up.u);
    bs_upload_loop_start(up.u, &l, 1, &ms);
    bs_texture_load *done = NULL;
    bs_upload_chunk r = BS_UPLOAD_MORE;
    for (int k = 0; k < 20 && r == BS_UPLOAD_MORE; k++) /* a chunk is rows of one level */
        r = bs_upload_loop_chunk(up.u, 1 << 20, &done);
    CHECK_INT(r, BS_UPLOAD_LAST);
    CHECK(done == &l);
    CHECK(!bs_upload_loop_busy(up.u));
    bs_upload_loop_end(up.u);
    CHECK_INT(bs_upload_loop_fences_out(up.u), 1);
    /* Its fence not signalled: not finished. */
    int frames = 0;
    real_wait = epoxy_glClientWaitSync;
    epoxy_glClientWaitSync = unsignalled_wait;
    CHECK(bs_upload_loop_retire(up.u, 8, &frames) == NULL);
    epoxy_glClientWaitSync = real_wait;
    CHECK_INT(frames, 0);
    CHECK_INT(bs_upload_loop_fences_out(up.u), 1);
    /* GL doesn't promise that a fence nobody flushed is unsignalled (a
     * driver may submit at glFenceSync or on its own; Mesa defers it), so
     * the image may come back before glFinish or only after it (Codex
     * R2T-3). Either way it comes back only with its fence's frame
     * retired, and exactly once. */
    bs_texture_load *back = bs_upload_loop_retire(up.u, 8, &frames);
    bool early = back != NULL;
    CHECK_INT(frames, early ? 1 : 0);
    CHECK_INT(bs_upload_loop_fences_out(up.u), early ? 0 : 1);
    if (!early) {
        glFinish();
        back = bs_upload_loop_retire(up.u, 8, &frames);
        CHECK_INT(frames, 1);
    }
    CHECK(back == &l);
    CHECK(back && !back->next);
    CHECK(bs_upload_loop_retire(up.u, 8, &frames) == NULL); /* reported once */
    CHECK_INT(frames, 0);
    CHECK_INT(bs_upload_loop_fences_out(up.u), 0);
    GLuint id = l.tex.id;
    glDeleteTextures(1, &id);
    bs_image_free(&l.pixels);
    uploader_free(&up);
}

static void case_the_ring_wraps_and_refuses_when_full(void)
{
    uploader up = uploader_new();
    bs_texture_load l = synthetic_load(2048, 2048); /* 21 MB with its mips: more than the 16 MB ring */
    bool no_ring;
    double ms;
    CHECK(bs_upload_loop_can_begin(up.u, &no_ring));
    bs_upload_loop_begin(up.u);
    bs_upload_loop_start(up.u, &l, 1, &ms);
    bs_texture_load *done = NULL;
    bs_upload_chunk r = BS_UPLOAD_MORE;
    int chunks = 0;
    while (r == BS_UPLOAD_MORE && chunks < 1000) {
        r = bs_upload_loop_chunk(up.u, 256 * 1024, &done);
        chunks += r == BS_UPLOAD_MORE;
    }
    CHECK_INT(r, BS_UPLOAD_RING_FULL);
    bs_upload_loop_end(up.u);
    fprintf(stderr, "  %d chunks of 256 KB before the ring was full\n", chunks);
    CHECK(chunks >= 60 && chunks <= 64);
    /* The frame retired: its space is free again, and the next chunk goes. */
    glFinish();
    int frames = 0;
    bs_upload_loop_retire(up.u, 8, &frames);
    CHECK_INT(frames, 1);
    CHECK(bs_upload_loop_can_begin(up.u, &no_ring));
    bs_upload_loop_begin(up.u);
    CHECK_INT(bs_upload_loop_chunk(up.u, 256 * 1024, &done), BS_UPLOAD_MORE);
    bs_upload_loop_end(up.u);
    glFinish();
    bs_upload_loop_retire(up.u, 8, &frames);
    GLuint id = l.tex.id;
    glDeleteTextures(1, &id);
    bs_image_free(&l.pixels);
    uploader_free(&up);
}

static void case_a_pooled_texture_is_taken_and_new_storage_is_reported(void)
{
    uploader up = uploader_new();
    bs_texture_load a = synthetic_load(240, 360), b = synthetic_load(240, 360);
    double ms;
    CHECK(bs_upload_loop_has_storage(up.u));
    CHECK(!bs_upload_loop_pooled(up.u, &a));
    CHECK(bs_upload_loop_start(up.u, &a, 1, &ms)); /* new storage */
    CHECK(bs_upload_loop_costs(up.u)->made_frame == 2);
    bs_texture_pool_put(up.pool, a.tex, a.levels); /* dropped: storage kept */
    CHECK(bs_upload_loop_pooled(up.u, &b));
    CHECK(!bs_upload_loop_start(up.u, &b, 5, &ms)); /* took it */
    CHECK(b.tex.id == a.tex.id);
    CHECK(bs_upload_loop_costs(up.u)->made_frame == 2);
    GLuint id = b.tex.id;
    glDeleteTextures(1, &id);
    bs_image_free(&a.pixels);
    bs_image_free(&b.pixels);
    uploader_free(&up);
}

static void case_premade_storage_is_what_the_first_upload_takes(void)
{
    uploader up = uploader_new();
    bs_texture_load l = synthetic_load(240, 360);
    double ms;
    unsigned id = bs_upload_loop_premake(up.u, 240, 360, l.levels, &ms);
    CHECK(id != 0);
    CHECK(!bs_upload_loop_start(up.u, &l, 1, &ms));
    CHECK(l.tex.id == id);
    GLuint gid = l.tex.id;
    glDeleteTextures(1, &gid);
    bs_image_free(&l.pixels);
    uploader_free(&up);
}

/* Eight 1920x1080 textures pooled at 4K (63 MB under its 96 MB cap), then
 * the framebuffer shrinks to 1080p: the pool drops down to its 24 MB cap
 * then, not at the next put (Codex R2T-2). */
static void case_the_pool_shrinks_with_the_framebuffer(void)
{
    bs_texture_pool *p = bs_texture_pool_create();
    bs_texture_pool_set_framebuffer(p, 3840, 2160);
    for (int i = 0; i < 8; i++) {
        GLuint id;
        glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D, id);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 1920, 1080);
        bs_texture_pool_put(p, (bs_texture){.id = id, .w = 1920, .h = 1080}, 1);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    size_t at_4k = bs_texture_pool_bytes(p);
    bs_texture_pool_set_framebuffer(p, 1920, 1080);
    size_t at_1080p = bs_texture_pool_bytes(p);
    int n = 0;
    size_t live = live_bytes_of(1920, 1080, &n);
    fprintf(stderr, "  pooled at 4K: %.1f MB; at 1080p: %.1f MB (%d such textures still on the GPU)\n",
            (double)at_4k / 1048576.0, (double)at_1080p / 1048576.0, n);
    CHECK(at_4k > (48u << 20));
    CHECK(at_1080p <= (24u << 20));
    CHECK(at_1080p > 0); /* trimmed, not emptied */
    CHECK(live <= (24u << 20));
    bs_texture_pool_destroy(p);
}

/* ---- gfx_prof.c: per-layer GPU time (D-textures stage 2b) ------------------ */

static double layer_ms[BS_GFX_LAYER_COUNT];
static int layer_frames;

static void layer_cb(void *ctx, int tag, const double ms[BS_GFX_LAYER_COUNT])
{
    (void)ctx;
    (void)tag;
    for (int i = 0; i < BS_GFX_LAYER_COUNT; i++)
        layer_ms[i] += ms[i];
    layer_frames++;
}

/* scene_t.c's frame (variant 1: the rail's drawer open), timed at level 2:
 * the backdrop, the card art, the ring and the rail take GPU time; text,
 * which it doesn't draw, takes none. Runs last: profiling stays on. */
static void case_layer_times(void)
{
    const unsigned char grey[4] = {90, 90, 90, 255}, red[4] = {200, 30, 30, 255};
    GLuint bd = solid_texture(grey), art = solid_texture(red);
    bs_gfx_prof_enable(2);
    memset(layer_ms, 0, sizeof layer_ms);
    layer_frames = 0;
    for (int f = 0; f < 4; f++) {
        bs_gfx_prof_frame_begin(f);
        bs_gfx_begin(1280, 720, bs_view_fit(1280, 720), BS_COLOR_BG);
        bs_rect panel = {0, 0, 300, BS_CANVAS_H};
        bs_gfx_set_occluder(&panel);
        bs_gfx_backdrop(bd, 2, 2, 1.0f, 0.8f, 0);
        bs_gfx_hgradient((bs_rect){0, 0, BS_CANVAS_W, BS_CANVAS_H}, (bs_color){0, 0, 0, 0.8f}, (bs_color){0, 0, 0, 0.1f});
        bs_rect clip = {320, 560, 1600, 420};
        bs_gfx_clip(&clip);
        for (int i = 0; i < 6; i++)
            bs_gfx_image((bs_rect){340 + i * 300.0f, 600, 280, 320}, 12, art, 1.0f);
        bs_gfx_clip(NULL);
        bs_gfx_ring((bs_rect){340, 600, 280, 320}, 12, 4, 18, (bs_color){1, 0.7f, 0.2f, 1});
        bs_gfx_prof_layer(BS_GFX_LAYER_RAIL);
        bs_gfx_rrect(panel, 0, (bs_color){0.1f, 0.1f, 0.12f, 1}, (bs_color){0.1f, 0.1f, 0.12f, 1});
        bs_gfx_prof_layer(BS_GFX_LAYER_AUTO);
        bs_gfx_end();
        bs_gfx_prof_frame_end();
    }
    glFinish();
    bs_gfx_prof_poll(layer_cb, NULL);
    fprintf(stderr, "  %d frames timed: backdrop %.3f, card art %.3f, ring %.3f, rail %.3f, text %.3f ms\n",
            layer_frames, layer_ms[BS_GFX_LAYER_BACKDROP], layer_ms[BS_GFX_LAYER_ART], layer_ms[BS_GFX_LAYER_RING],
            layer_ms[BS_GFX_LAYER_RAIL], layer_ms[BS_GFX_LAYER_TEXT]);
    CHECK_INT(layer_frames, 4);
    CHECK(layer_ms[BS_GFX_LAYER_BACKDROP] > 0);
    CHECK(layer_ms[BS_GFX_LAYER_ART] > 0);
    CHECK(layer_ms[BS_GFX_LAYER_RING] > 0);
    CHECK(layer_ms[BS_GFX_LAYER_RAIL] > 0);
    CHECK(layer_ms[BS_GFX_LAYER_TEXT] == 0);
    glDeleteTextures(1, &bd);
    glDeleteTextures(1, &art);
}

/* ---- The glyph atlas when full (UR-11; atlas_t.c) --------------------------- */

static void case_atlas_full(void)
{
    static bs_atlas_alloc a;
    bs_atlas_alloc_init(&a, 2048, 1);
    bs_atlas_place at;
    /* Frame 1 fills the atlas: half with class-20 shelves, half with class-24 (glyphs 30 wide). */
    int n20 = 0, n24 = 0;
    for (;;) {
        bool ok;
        if (a.next_y < 1024)
            ok = bs_atlas_alloc_place(&a, 30, 20, 1, false, &at), n20 += ok;
        else
            ok = bs_atlas_alloc_place(&a, 30, 24, 1, false, &at), n24 += ok;
        if (!ok)
            break;
    }
    while (bs_atlas_alloc_place(&a, 30, 20, 1, false, &at))
        n20++;
    /* Frame 5: every class-20 shelf is drawn (touched); the class-24 shelves are not. New h=20 glyphs arrive. */
    for (int i = 0; i < a.count; i++)
        if (a.shelves[i].h == 20)
            bs_atlas_alloc_touch(&a, a.shelves[i].y, 5);
    int emptied = 0, placed = 0;
    for (int g = 0; g < 60; g++) {
        if (!bs_atlas_alloc_place(&a, 30, 20, 5, true, &at))
            break; /* text.c then clears the whole atlas */
        placed++;
        if (at.empty_y1 > at.empty_y0)
            emptied++;
    }
    fprintf(stderr, "  filled with %d h20 and %d h24 glyphs; frame 5: %d of 60 new h20 glyphs placed, %d shelves "
                    "emptied for them (a shelf holds %d)\n",
            n20, n24, placed, emptied, 2048 / 31);
    CHECK_INT(placed, 60);
    CHECK_AT(emptied <= 1, __FILE__, __LINE__, "%d shelves emptied for 60 glyphs, expected 1", emptied);
}

/* ---- The cases -------------------------------------------------------------- */

typedef struct gl_case {
    const char *name;
    void (*fn)(void);
    const char *known; /* the finding that makes it fail today, or NULL */
} gl_case;

static const gl_case cases[] = {
    {"prewarm_keeps_its_programs", case_prewarm_keeps_its_programs, NULL},
    {"text_control_chars", case_text_control_chars, NULL},
    {"text_latin", case_text_latin, NULL},
    {"text_other_scripts", case_text_other_scripts, "UR-18"},
    {"tint_over_quad", case_tint_over_quad, NULL},
    {"tint_nothing", case_tint_nothing, NULL},
    {"tint_base_only", case_tint_base_only, NULL},
    {"gl_state_after_end", case_gl_state_after_end, NULL},
    {"base_link_fails", case_base_link_fails, NULL},
    {"text_one_more_face", case_text_one_more_face, NULL},
    {"text_full_table", case_text_full_table, NULL},
    {"atlas_full", case_atlas_full, NULL},
    {"fb_grows", case_fb_grows, NULL},
    {"fb_grows_thread", case_fb_grows_thread, NULL},
    {"fb_grows_uploading", case_fb_grows_uploading, NULL},
    {"fb_grows_fenced", case_fb_grows_fenced, NULL},
    {"too_small_upload_asks_for_a_frame", case_too_small_upload_asks_for_a_frame, NULL},
    {"too_small_load_asks_for_a_frame", case_too_small_load_asks_for_a_frame, NULL},
    {"too_small_load_asks_for_a_frame_thread", case_too_small_load_asks_for_a_frame_thread, NULL},
    {"missing_loads_free_places_for_a_frame", case_missing_loads_free_places_for_a_frame, NULL},
    {"offscreen_loads_free_places_for_a_frame", case_offscreen_loads_free_places_for_a_frame, NULL},
    {"offscreen_loads_free_places_for_a_frame_thread", case_offscreen_loads_free_places_for_a_frame_thread, NULL},
    {"offscreen_loads_alone_ask_for_no_frame", case_offscreen_loads_alone_ask_for_no_frame, NULL},
    {"search_poster_own_entry", case_search_poster_own_entry, NULL},
    {"bad_file", case_bad_file, NULL},
    {"program_cache_sweeps_temps", case_program_cache_sweeps_temps, NULL},
    {"pool_bytes", case_pool_bytes, NULL},
    {"guards_without_switches", case_guards_without_switches, NULL},
    {"home_shown_first", case_home_shown_first, NULL},
    {"home_prefetched_first", case_home_prefetched_first, NULL},
    {"pump_idle", case_pump_idle, NULL},
    {"pump_idle_card_shown", case_pump_idle_card_shown, NULL},
    {"prefetch_over_cap_stops_the_pump_until_a_frame", case_prefetch_over_cap_stops_the_pump_until_a_frame, NULL},
    {"a_finished_load_restarts_the_pump", case_a_finished_load_restarts_the_pump, NULL},
    {"art_ready_drawn_or_prefetched_asks_for_a_frame", case_art_ready_drawn_or_prefetched_asks_for_a_frame, NULL},
    {"art_ready_unknown_or_stale_asks_for_none", case_art_ready_unknown_or_stale_asks_for_none, NULL},
    {"no_file_while_made_asks_for_a_frame_when_asked", case_no_file_while_made_asks_for_a_frame_when_asked, NULL},
    {"every_row_of_every_level_arrives", case_every_row_of_every_level_arrives, NULL},
    {"an_image_is_not_finished_before_its_fence", case_an_image_is_not_finished_before_its_fence, NULL},
    {"the_ring_wraps_and_refuses_when_full", case_the_ring_wraps_and_refuses_when_full, NULL},
    {"a_pooled_texture_is_taken_and_new_storage_is_reported", case_a_pooled_texture_is_taken_and_new_storage_is_reported,
     NULL},
    {"premade_storage_is_what_the_first_upload_takes", case_premade_storage_is_what_the_first_upload_takes, NULL},
    {"the_pool_shrinks_with_the_framebuffer", case_the_pool_shrinks_with_the_framebuffer, NULL},
    {"layer_times", case_layer_times, NULL}, /* last: profiling stays on */
};

static bool chosen(int argc, char **argv, const char *name)
{
    if (argc < 2)
        return true;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], name))
            return true;
    return false;
}

int main(int argc, char **argv)
{
    rgl_clean_env();
    rgl_upload_contexts = false; /* uploads on the loop thread: deterministic, and Windows' default */
    const char *why = NULL;
    if (!rgl_open(&why)) {
        fprintf(stderr, "skipped: %s\n", why);
        return RGL_SKIP;
    }
    bs_log_set_sink(log_sink, NULL);
    char *err = NULL;
    if (!bs_gfx_init(&err)) {
        fprintf(stderr, "bs_gfx_init: %s\n", err ? err : "?");
        return 1;
    }
    int known_failed = 0, unexpected = 0;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        const gl_case *c = &cases[i];
        if (!chosen(argc, argv, c->name))
            continue;
        test_current = c->name;
        int before = test_failures;
        double t0 = now_ms();
        c->fn();
        double ms = now_ms() - t0;
        bool failed = test_failures != before;
        if (c->known && failed) {
            test_failures = before; /* expected: not counted */
            known_failed++;
            fprintf(stderr, "KNOWN (%s) %s (%.0f ms)\n", c->known, c->name, ms);
        } else if (c->known) {
            unexpected++;
            fprintf(stderr, "UNEXPECTED PASS (%s) %s (%.0f ms): clear its known mark in cases[]\n", c->known, c->name,
                    ms);
        } else
            fprintf(stderr, "%s %s (%.0f ms)\n", failed ? "FAIL" : "ok  ", c->name, ms);
    }
    bs_gfx_shutdown();
    rgl_close();
    fprintf(stderr, "%d known failures, %d known cases passed\n", known_failed, unexpected);
    return test_report();
}
