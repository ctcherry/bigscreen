/* The bench's report from a fixed, made-up run (src/ui/bench_testing.h;
 * ticket 93): the text and the JSON must stay what they were before the
 * report was split out of bench.c. The copies kept in tests/fixtures/bench/
 * were written by the code before the split; a change to the numbers shows
 * here as a difference.
 *
 * The kept copies' folder comes from $BENCH_GOLDEN_DIR (Meson sets it; in
 * the Windows test zip, tests.json points it at the zip's fixtures/bench),
 * and the reports are written to a new temp folder, so the test runs from
 * the test zip on a PC as well as from the build folder.
 *
 * BIGSCREEN_BENCH_GOLDEN_WRITE=<dir> writes this build's (normalised)
 * report there instead of comparing, to make new copies on purpose. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../platform/osfile_test_os.h"
#include "../test.h"
#include "core/screen_model.h"
#include "ui/bench.h"
#include "ui/bench_os.h"
#include "ui/bench_report.h"
#include "ui/bench_testing.h"
#include "ui/cold_start.h"
#include "ui/pacer.h"

/* The kept copies, from $BENCH_GOLDEN_DIR, and this run's temp folder. */
static const char *golden_dir;
static char *out_dir;

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    size_t cap = 1 << 16, n = 0;
    char *s = malloc(cap);
    for (size_t got; (got = fread(s + n, 1, cap - n - 1, f)) > 0;) {
        n += got;
        if (n + 1 == cap)
            s = realloc(s, cap *= 2);
    }
    fclose(f);
    s[n] = '\0';
    return s;
}

/* Replaces every `from` in *s with `to`. */
static void replace_all(char **s, const char *from, const char *to)
{
    size_t fl = strlen(from), tl = strlen(to), count = 0;
    if (!fl)
        return;
    for (const char *p = *s; (p = strstr(p, from)); p += fl)
        count++;
    if (!count)
        return;
    char *out = malloc(strlen(*s) + count * (tl > fl ? tl - fl : 0) + 1), *o = out;
    for (const char *p = *s, *q; ; p = q + fl) {
        q = strstr(p, from);
        if (!q) {
            strcpy(o, p);
            break;
        }
        memcpy(o, p, (size_t)(q - p));
        o += q - p;
        memcpy(o, to, tl);
        o += tl;
    }
    free(*s);
    *s = out;
}

/* What differs by OS or build, not by the numbers: carriage returns, the
 * OS's wording for its context switches, where the JSON went, and the
 * padding around those words. */
static void normalise(char **s, const char *json_path)
{
    replace_all(s, "\r", "");
    replace_all(s, bs_bench_os_wakeup_bar, "<wakeup bar>");
    replace_all(s, bs_bench_os_switches_label, "<switches>");
    replace_all(s, json_path, "<json>");
    char *w = *s;
    for (const char *r = *s; *r; r++)
        if (!(*r == ' ' && w > *s && w[-1] == ' '))
            *w++ = *r;
    *w = '\0';
}

static void write_file(const char *path, const char *s)
{
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        fputs(s, f);
        fclose(f);
    }
}

/* The first line where they differ, for the failure message. */
static void check_same(const char *what, const char *got, const char *want)
{
    if (!got || !want) {
        CHECK_AT(0, __FILE__, __LINE__, "%s: missing (%s)", what, got ? "the kept copy" : "this build's");
        return;
    }
    if (strcmp(got, want) == 0) {
        CHECK(1);
        return;
    }
    int line = 1;
    const char *g = got, *w = want;
    while (*g && *g == *w) {
        line += *g == '\n';
        g++;
        w++;
    }
    const char *gl = g, *wl = w;
    while (gl > got && gl[-1] != '\n')
        gl--;
    while (wl > want && wl[-1] != '\n')
        wl--;
    CHECK_AT(0, __FILE__, __LINE__, "%s differs at line %d:\n  now:  %.*s\n  kept: %.*s", what, line,
             (int)strcspn(gl, "\n"), gl, (int)strcspn(wl, "\n"), wl);
}

static void test_the_report_of_a_fixed_run_is_unchanged(void)
{
    char json_path[1024], text_path[1024];
    snprintf(json_path, sizeof json_path, "%s/bench-report-test.json", out_dir);
    snprintf(text_path, sizeof text_path, "%s/bench-report-test.txt", out_dir);
    bs_cold_reset();
    bs_bench *b = bs_bench_fixture(json_path);
    FILE *out = fopen(text_path, "wb");
    CHECK(out != NULL);
    if (!out)
        return;
    bool pass = bs_bench_finish_to(b, "wayland", "Mesa Intel(R) UHD Graphics 630 (CFL GT2) \"fixture\"", 3840, 2160, out);
    fclose(out);
    bs_bench_destroy(b);
    CHECK(!pass); /* the fixture's late frames fail a bar or two */

    char *text = slurp(text_path), *json = slurp(json_path);
    CHECK(text && json);
    if (!text || !json)
        return;
    normalise(&text, json_path);
    normalise(&json, json_path);
    const char *dir = getenv("BIGSCREEN_BENCH_GOLDEN_WRITE");
    if (dir && dir[0]) {
        char p[1024];
        snprintf(p, sizeof p, "%s/report.txt", dir);
        write_file(p, text);
        snprintf(p, sizeof p, "%s/report.json", dir);
        write_file(p, json);
        fprintf(stderr, "wrote the report's copies to %s\n", dir);
    } else {
        char p[1024];
        snprintf(p, sizeof p, "%s/report.txt", golden_dir);
        char *want_text = slurp(p);
        snprintf(p, sizeof p, "%s/report.json", golden_dir);
        char *want_json = slurp(p);
        if (want_text)
            normalise(&want_text, json_path);
        if (want_json)
            normalise(&want_json, json_path);
        check_same("the text report", text, want_text);
        check_same("the JSON", json, want_json);
        free(want_text);
        free(want_json);
    }
    free(text);
    free(json);
}

/* ---- A small JSON reader, for the test below ---------------------------- */

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } jtype;
typedef struct jval {
    jtype t;
    double num;
    bool b;
    char *str;                 /* J_STR */
    struct jval **items;       /* J_ARR / J_OBJ values */
    char **keys;               /* J_OBJ */
    size_t n;
} jval;

typedef struct { const char *p; bool bad; } jin;

static void jws(jin *in)
{
    while (*in->p == ' ' || *in->p == '\n' || *in->p == '\t' || *in->p == '\r')
        in->p++;
}

static char *jstring(jin *in)
{
    if (*in->p != '"') {
        in->bad = true;
        return NULL;
    }
    in->p++;
    size_t cap = 64, n = 0;
    char *s = malloc(cap);
    while (*in->p && *in->p != '"') {
        char c = *in->p++;
        if (c == '\\') {
            char e = *in->p++;
            if (e == 'u') {
                unsigned v = 0;
                for (int k = 0; k < 4; k++) {
                    char h = *in->p++;
                    v = v * 16 + (unsigned)(h >= 'a' ? h - 'a' + 10 : h >= 'A' ? h - 'A' + 10 : h - '0');
                }
                c = (char)v;
            } else if (e == 'n') {
                c = '\n';
            } else if (e == '"' || e == '\\' || e == '/') {
                c = e;
            } else {
                in->bad = true;
            }
        } else if ((unsigned char)c < 0x20) {
            in->bad = true; /* a raw control character */
        }
        if (n + 2 > cap)
            s = realloc(s, cap *= 2);
        s[n++] = c;
    }
    if (*in->p != '"')
        in->bad = true;
    else
        in->p++;
    s[n] = '\0';
    return s;
}

static jval *jparse(jin *in);

static void jadd(jval *v, char *key, jval *item)
{
    v->items = realloc(v->items, (v->n + 1) * sizeof *v->items);
    v->keys = realloc(v->keys, (v->n + 1) * sizeof *v->keys);
    v->items[v->n] = item;
    v->keys[v->n] = key;
    v->n++;
}

static jval *jparse(jin *in)
{
    jws(in);
    jval *v = calloc(1, sizeof *v);
    char c = *in->p;
    if (c == '{' || c == '[') {
        bool obj = c == '{';
        v->t = obj ? J_OBJ : J_ARR;
        in->p++;
        jws(in);
        if (*in->p == (obj ? '}' : ']')) {
            in->p++;
            return v;
        }
        while (!in->bad) {
            jws(in);
            char *key = NULL;
            if (obj) {
                key = jstring(in);
                jws(in);
                if (*in->p != ':')
                    in->bad = true;
                in->p++;
            }
            jadd(v, key, jparse(in));
            jws(in);
            if (*in->p == ',') {
                in->p++;
                continue;
            }
            if (*in->p == (obj ? '}' : ']')) {
                in->p++;
                break;
            }
            in->bad = true;
        }
    } else if (c == '"') {
        v->t = J_STR;
        v->str = jstring(in);
    } else if (strncmp(in->p, "null", 4) == 0) {
        in->p += 4;
    } else if (strncmp(in->p, "true", 4) == 0 || strncmp(in->p, "false", 5) == 0) {
        v->t = J_BOOL;
        v->b = *in->p == 't';
        in->p += v->b ? 4 : 5;
    } else {
        char *end;
        v->t = J_NUM;
        v->num = strtod(in->p, &end);
        if (end == in->p)
            in->bad = true;
        in->p = end;
    }
    return v;
}

static void jfree(jval *v)
{
    if (!v)
        return;
    for (size_t i = 0; i < v->n; i++) {
        jfree(v->items[i]);
        free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->str);
    free(v);
}

static const jval *jget(const jval *v, const char *key)
{
    for (size_t i = 0; v && v->t == J_OBJ && i < v->n; i++)
        if (strcmp(v->keys[i], key) == 0)
            return v->items[i];
    return NULL;
}

/* A fixed results struct (no bench, no measuring): one windowed animating
 * phase with a late frame, the idle phase, the rest not run. */
static void fixed_results(bs_bench_results *r)
{
    memset(r, 0, sizeof *r);
    static const char *const names[BS_BENCH_REPORT_PHASES] = {"load", "idle", "home-scroll", "home-fanart",
                                                             "movies-grid", "fast-scroll", "pages", "return",
                                                             "standby", "hidden"};
    for (int i = 0; i < BS_BENCH_REPORT_PHASES; i++) {
        r->ph[i].name = names[i];
        r->ph[i].what = "a \"phase\"";
        r->ph[i].animating = i >= 2 && i <= 7;
        r->ph[i].idle = i == 1;
        r->ph[i].silent = i >= 8;
        r->ph[i].is_return = i == 7;
    }
    r->backend = "x11";
    r->gl_renderer = "llvmpipe \\ \"quoted\"";
    r->fb_w = 1920;
    r->fb_h = 1080;
    r->hz = 60;
    r->budget_ms = 1000.0 / 60;
    r->pacing = r->pacing_json = "swap_interval";
    r->timer_queries = true;
    r->cold_ms = 640;
    r->stage_n = 1;
    r->stage_name[0] = "home";
    r->stage_ms[0] = 640;
    r->complete = true;
    r->switches_label = "voluntary context switches";
    r->wakeup_bar = "idle wakeups per second";
    bs_bench_phase_result *idle = &r->ph[1];
    idle->ran = true;
    idle->secs = 10;
    idle->cpu_pct = 0.2;
    idle->switches_known = true;
    bs_bench_split_init(&idle->split, 10);
    bs_bench_split_add(&idle->split, "bigscreen", true, 2);
    bs_bench_phase_result *p = &r->ph[2];
    p->ran = true;
    p->secs = 8;
    p->frames = 480;
    p->swap_intervals = p->fps_intervals = 479;
    p->slots = 480;
    p->missed = 6; /* 1.25% of the slots: over the bar */
    p->missed_pct = 600.0 / 480;
    p->i50 = 16.7;
    p->i99 = 33.4;
    p->fps = p->fps_all = 59.9;
    p->c50 = 2;
    p->c95 = 3;
    p->g95 = 2;
    p->t95 = 5;
    p->tot_n = 480;
    p->gpu_busy_per_frame = NAN;
    p->mhz_p50 = p->mhz_mean = NAN;
    idle->gpu_busy_per_frame = idle->mhz_p50 = idle->mhz_mean = NAN;
    for (int i = 0; i < BS_BENCH_REPORT_PHASES; i++)
        if (r->ph[i].ran)
            r->ph[i].l50 = r->ph[i].l99 = r->ph[i].cb50 = r->ph[i].cb99 = r->ph[i].rdy50 = r->ph[i].rdy95 =
                r->ph[i].rdymax = r->ph[i].wait95 = r->ph[i].wait99 = r->ph[i].gpu_mean = NAN;
    idle->i50 = idle->i99 = idle->c50 = idle->c95 = idle->g95 = idle->t95 = NAN;
}

static void test_a_fixed_results_struct_renders_valid_json(void)
{
    bs_bench_results *r = malloc(sizeof *r);
    fixed_results(r);
    bs_bench_report_judge(r);
    /* Judged: home-scroll's cost, missed vsyncs, frame rate; idle's frames,
     * wakeups, two info rows, the guard (skipped: no baseline), CPU; the
     * animating phases that never ran; load; standby skipped. */
    CHECK(bs_bench_report_held(r) == false); /* five animating phases never ran */
    char path[1024];
    snprintf(path, sizeof path, "%s/bench-report-fixed.json", out_dir);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f) {
        free(r);
        return;
    }
    bs_bench_report_json(r, f);
    fclose(f);
    char *text = slurp(path);
    CHECK(text != NULL);
    jin in = {text, false};
    jval *root = text ? jparse(&in) : NULL;
    if (root)
        jws(&in);
    CHECK(root && !in.bad && *in.p == '\0'); /* valid, and nothing after it */
    CHECK(root && root->t == J_OBJ);
    const jval *gl = jget(root, "gl_renderer");
    CHECK(gl && gl->t == J_STR && strcmp(gl->str, "llvmpipe \\ \"quoted\"") == 0);
    const jval *phases = jget(root, "phases");
    CHECK(phases && phases->t == J_ARR && phases->n == 2); /* the two that ran */
    const jval *hs = phases && phases->n == 2 ? phases->items[1] : NULL;
    CHECK(hs && jget(hs, "name") && strcmp(jget(hs, "name")->str, "home-scroll") == 0);
    CHECK(hs && jget(hs, "missed_vsyncs") && jget(hs, "missed_vsyncs")->num == 6);
    CHECK(hs && jget(hs, "latency_p50_ms") && jget(hs, "latency_p50_ms")->t == J_NULL);
    CHECK(hs && jget(hs, "description") && strcmp(jget(hs, "description")->str, "a \"phase\"") == 0);
    const jval *bars = jget(root, "bars");
    CHECK(bars && bars->t == J_ARR);
    int fails = 0, passes = 0;
    for (size_t i = 0; bars && i < bars->n; i++) {
        const jval *res = jget(bars->items[i], "result");
        fails += res && strcmp(res->str, "FAIL") == 0;
        passes += res && strcmp(res->str, "PASS") == 0;
    }
    CHECK_INT(fails, 6); /* home-scroll's missed vsyncs, five phases that never ran */
    CHECK(passes >= 5);
    const jval *pass = jget(root, "pass");
    CHECK(pass && pass->t == J_BOOL && !pass->b);
    const jval *complete = jget(root, "complete");
    CHECK(complete && complete->t == J_BOOL && complete->b);
    jfree(root);
    free(text);
    free(r);
}

/* Codex UX5: frame hooks with timer queries answered by a fake. A frame's
 * query may be done by its own swap (the swap waited for the screen) or
 * only some swaps later; either way its GPU time must reach the frame's
 * trace row and presentation record, so the discarded frames' GPU total
 * counts it. */
typedef struct fake_gpu {
    int delay[4]; /* polls a frame's query answers "not yet" */
    int asked[4];
} fake_gpu;

static double fake_ms(long frame) { return 1.0 + (double)frame; }

static bool fake_result(void *ctx, long frame, double *ms)
{
    fake_gpu *f = ctx;
    if (frame < 0 || frame >= 4)
        return false;
    if (f->asked[frame]++ < f->delay[frame])
        return false;
    *ms = fake_ms(frame);
    return true;
}

static void test_a_query_done_at_its_swap_reaches_its_frame(void)
{
    fake_gpu f = {.delay = {0, 2, 0, 0}}; /* frame 1's query is late by two swaps */
    bs_bench *b = bs_bench_hooks_fixture();
    bs_bench_fake_queries(b, fake_result, &f);
    bs_screen_model model;
    memset(&model, 0, sizeof model);
    double t = 1000;
    for (int k = 0; k < 4; k++) {
        bs_bench_frame_begin(b);
        bs_bench_frame_end(b);
        bs_bench_swapped(b, t += 16.7, &model);
    }
    CHECK_INT(bs_bench_rows(b), 4);
    for (size_t k = 0; k < 4; k++)
        CHECK(fabs(bs_bench_row_gpu(b, k) - fake_ms((long)k)) < 1e-6);
    for (uint64_t k = 0; k < 4; k++) /* frames 0 and 1 discarded, 2 and 3 shown */
        bs_bench_presented(b, &(bs_pacer_presented){.frame = k, .presented = k >= 2, .time_ms = -1});
    size_t n = 0;
    const bs_bench_present *pres = bs_bench_presents(b, &n);
    CHECK_INT(n, 4);
    for (size_t k = 0; k < n; k++)
        CHECK(fabs(pres[k].gpu_ms - fake_ms((long)k)) < 1e-6);
    bs_bench_present_sum sum;
    bs_bench_present_summarize(pres, n, -1, &sum);
    CHECK_INT(sum.discarded, 2);
    CHECK(fabs(sum.discarded_gpu_ms - (fake_ms(0) + fake_ms(1))) < 1e-6);
    bs_bench_destroy(b);
}

/* Ticket 161: home-scroll skipped (no Home row long enough to scroll) is a
 * skip bar with its reason, in the text and the JSON, not "it never
 * started"'s failure. */
static void test_a_skipped_home_scroll_is_a_skip_bar_not_a_failure(void)
{
    bs_bench_results *r = malloc(sizeof *r);
    fixed_results(r);
    r->ph[2].ran = false; /* home-scroll */
    bs_bench_report_judge(r);
    int fails_unskipped = 0;
    for (int i = 0; i < r->nb; i++)
        fails_unskipped += r->bars[i].v == BS_BENCH_BAR_FAIL;
    CHECK_INT(fails_unskipped, 6); /* never entered without a reason: it fails (ticket 80) */

    r->ph[2].skipped = "no Home row with 12 cards to scroll";
    bs_bench_report_judge(r);
    int fails = 0, hs_bars = 0;
    for (int i = 0; i < r->nb; i++) {
        fails += r->bars[i].v == BS_BENCH_BAR_FAIL;
        if (strcmp(r->bars[i].phase, "home-scroll") == 0) {
            hs_bars++;
            CHECK(r->bars[i].v == BS_BENCH_BAR_SKIP);
            CHECK(r->bars[i].note && strcmp(r->bars[i].note, "no Home row with 12 cards to scroll") == 0);
        }
    }
    CHECK_INT(hs_bars, 1);
    CHECK_INT(fails, 5); /* home-fanart to return never ran, and home-scroll's own bars are gone */

    char path[1024];
    snprintf(path, sizeof path, "%s/bench-report-skip.txt", out_dir);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        bs_bench_report_text(r, f);
        fclose(f);
        char *text = slurp(path);
        CHECK(text && strstr(text, "  skip  home-scroll ") != NULL);
        CHECK(text && strstr(text, "[no Home row with 12 cards to scroll]") != NULL);
        CHECK(text && strstr(text, "home-scroll was not measured: no Home row with 12 cards to scroll") != NULL);
        free(text);
    }
    snprintf(path, sizeof path, "%s/bench-report-skip.json", out_dir);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        bs_bench_report_json(r, f);
        fclose(f);
        char *text = slurp(path);
        jin in = {text, false};
        jval *root = text ? jparse(&in) : NULL;
        CHECK(root && !in.bad);
        const jval *bars = root ? jget(root, "bars") : NULL;
        int skips = 0;
        for (size_t i = 0; bars && i < bars->n; i++) {
            const jval *ph = jget(bars->items[i], "phase"), *res = jget(bars->items[i], "result"),
                       *note = jget(bars->items[i], "note");
            if (ph && strcmp(ph->str, "home-scroll") == 0) {
                skips++;
                CHECK(res && strcmp(res->str, "skip") == 0);
                CHECK(note && strcmp(note->str, "no Home row with 12 cards to scroll") == 0);
            }
        }
        CHECK_INT(skips, 1);
        if (root)
            jfree(root);
        free(text);
    }
    free(r);
}

/* Codex R2L-2 (ticket 208): Play showed a message, so the script skipped
 * the return phase (return_skipped), yet uncovering the textures after the
 * message screen counted a return. None of the phase's bars is judged on
 * the message screen's frames, and the text has no "way back" numbers. */
static void test_a_return_phase_the_script_skipped_has_only_skip_bars(void)
{
    bs_bench_results *r = malloc(sizeof *r);
    fixed_results(r);
    bs_bench_phase_result *p = &r->ph[7]; /* return */
    p->ran = true;
    p->secs = 5;
    p->returns = 1;
    p->return_makes = 3;
    p->back_frames = 12;
    p->back_intervals = 11;
    p->back_missed = 5;
    r->return_skipped = true;
    bs_bench_report_judge(r);
    int ret_bars = 0;
    for (int i = 0; i < r->nb; i++)
        if (strcmp(r->bars[i].phase, "return") == 0) {
            ret_bars++;
            CHECK_AT(r->bars[i].v == BS_BENCH_BAR_SKIP, __FILE__, __LINE__, "\"%s\" is judged, not skipped",
                     r->bars[i].what);
        }
    CHECK(ret_bars >= 2);

    char path[1024];
    snprintf(path, sizeof path, "%s/bench-report-return-skip.txt", out_dir);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        bs_bench_report_text(r, f);
        fclose(f);
        char *text = slurp(path);
        CHECK_NOT_CONTAINS(text, "the way back from playback (ticket 41), return:");
        CHECK_CONTAINS(text, "the way back from playback (ticket 41) was not measured");
        free(text);
    }
    free(r);
}

/* Ticket 256: winbox's rc.3 run 1, idle with the Artwork Pipeline
 * making 133 images: the idle bars are skipped with the cause, in the text
 * and the JSON, with the wait before idle reported; the same numbers with
 * artwork quiet still fail. */
static void test_idle_measured_while_artwork_was_busy_is_skipped_with_the_cause(void)
{
    bs_bench_results *r = malloc(sizeof *r);
    fixed_results(r);
    bs_bench_phase_result *idle = &r->ph[1];
    idle->cpu_pct = 96.7; /* over the 1% bar */
    bs_bench_report_judge(r);
    int idle_fails = 0;
    for (int i = 0; i < r->nb; i++)
        idle_fails += strcmp(r->bars[i].phase, "idle") == 0 && r->bars[i].v == BS_BENCH_BAR_FAIL;
    CHECK(idle_fails >= 1); /* artwork quiet: a real idle regression fails */

    idle->art_made = 133;
    r->art_known = true;
    r->art_capped = true;
    r->art_waited_ms = 60000;
    r->art_wait_made = 412;
    bs_bench_report_judge(r);
    int idle_bars = 0;
    for (int i = 0; i < r->nb; i++) {
        if (strcmp(r->bars[i].phase, "idle") != 0 || r->bars[i].v == BS_BENCH_BAR_INFO)
            continue;
        idle_bars++;
        CHECK(r->bars[i].v == BS_BENCH_BAR_SKIP);
        CHECK(r->bars[i].note && strcmp(r->bars[i].note, "measured while artwork was busy: 133 images made") == 0);
    }
    CHECK(idle_bars >= 3); /* frames drawn, wakeups, CPU at least */

    char path[1024];
    snprintf(path, sizeof path, "%s/bench-report-art.txt", out_dir);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        bs_bench_report_text(r, f);
        fclose(f);
        char *text = slurp(path);
        CHECK(text && strstr(text, "[measured while artwork was busy: 133 images made]") != NULL);
        CHECK(text && strstr(text, "idle was measured while artwork was busy (133 images made during it)") != NULL);
        CHECK(text && strstr(text, "waited 60.0 s for the Artwork Pipeline to go quiet before idle (412 images made "
                                   "meanwhile); it was still busy at the cap") != NULL);
        free(text);
    }
    snprintf(path, sizeof path, "%s/bench-report-art.json", out_dir);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        bs_bench_report_json(r, f);
        fclose(f);
        char *text = slurp(path);
        jin in = {text, false};
        jval *root = text ? jparse(&in) : NULL;
        CHECK(root && !in.bad);
        const jval *wait = root ? jget(root, "artwork_wait") : NULL;
        CHECK(wait && jget(wait, "images_made") && jget(wait, "images_made")->num == 412);
        CHECK(wait && jget(wait, "capped") && jget(wait, "capped")->b);
        const jval *bars = root ? jget(root, "bars") : NULL;
        int skips = 0;
        for (size_t i = 0; bars && i < bars->n; i++) {
            const jval *ph = jget(bars->items[i], "phase"), *res = jget(bars->items[i], "result"),
                       *note = jget(bars->items[i], "note");
            if (ph && strcmp(ph->str, "idle") == 0 && res && strcmp(res->str, "skip") == 0 && note &&
                strcmp(note->str, "measured while artwork was busy: 133 images made") == 0)
                skips++;
        }
        CHECK_INT(skips, idle_bars);
        if (root)
            jfree(root);
        free(text);
    }
    free(r);
}

/* Ticket 257: run-start misses on their own line beside the missed-vsyncs
 * bar, and in the JSON; information only, the bar's verdict unchanged. */
static void test_run_start_misses_are_reported_beside_the_bar(void)
{
    bs_bench_results *r = malloc(sizeof *r);
    fixed_results(r);
    bs_bench_phase_result *p = &r->ph[2]; /* home-scroll: 6 missed in 480 slots */
    p->runs = 12;
    p->runs_start_missed = 4;
    p->start_missed = 5;
    p->start_slots = 40;
    bs_bench_report_judge(r);
    int at = -1;
    for (int i = 0; i < r->nb; i++)
        if (strcmp(r->bars[i].phase, "home-scroll") == 0 && strcmp(r->bars[i].what, "missed vsyncs") == 0)
            at = i;
    CHECK(at >= 0 && r->bars[at].v == BS_BENCH_BAR_FAIL); /* 1.25%: the bar's rule unchanged */
    CHECK(at >= 0 && at + 1 < r->nb && r->bars[at + 1].v == BS_BENCH_BAR_INFO &&
          strcmp(r->bars[at + 1].what, "missed vsyncs at run starts (frames 2-4)") == 0);
    const char *want = "4 of 12 runs (5 missed in 40 slots); steady state 1 missed in 440 slots, 0.23%";
    CHECK(at >= 0 && r->bars[at + 1].note && strcmp(r->bars[at + 1].note, want) == 0);

    char path[1024];
    snprintf(path, sizeof path, "%s/bench-report-runstart.txt", out_dir);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        bs_bench_report_text(r, f);
        fclose(f);
        char *text = slurp(path);
        CHECK(text && strstr(text, "info  home-scroll  missed vsyncs at run starts (frames 2-4): 4 of 12 runs") != NULL);
        free(text);
    }
    snprintf(path, sizeof path, "%s/bench-report-runstart.json", out_dir);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        bs_bench_report_json(r, f);
        fclose(f);
        char *text = slurp(path);
        jin in = {text, false};
        jval *root = text ? jparse(&in) : NULL;
        CHECK(root && !in.bad);
        const jval *phases = root ? jget(root, "phases") : NULL;
        const jval *hs = phases && phases->n == 2 ? phases->items[1] : NULL;
        CHECK(hs && jget(hs, "run_starts") && jget(hs, "run_starts")->num == 12);
        CHECK(hs && jget(hs, "runs_with_start_misses") && jget(hs, "runs_with_start_misses")->num == 4);
        CHECK(hs && jget(hs, "run_start_missed_vsyncs") && jget(hs, "run_start_missed_vsyncs")->num == 5);
        CHECK(hs && jget(hs, "steady_missed_vsyncs") && jget(hs, "steady_missed_vsyncs")->num == 1);
        CHECK(hs && jget(hs, "steady_slots") && jget(hs, "steady_slots")->num == 440);
        if (root)
            jfree(root);
        free(text);
    }
    free(r);
}

int main(void)
{
    golden_dir = getenv("BENCH_GOLDEN_DIR");
    if (!golden_dir || !golden_dir[0]) {
        fprintf(stderr, "BENCH_GOLDEN_DIR is not set (meson and tests.json set it)\n");
        return 99;
    }
    out_dir = osfile_test_temp_dir();
    RUN(test_the_report_of_a_fixed_run_is_unchanged);
    RUN(test_a_fixed_results_struct_renders_valid_json);
    RUN(test_a_query_done_at_its_swap_reaches_its_frame);
    RUN(test_a_skipped_home_scroll_is_a_skip_bar_not_a_failure);
    RUN(test_idle_measured_while_artwork_was_busy_is_skipped_with_the_cause);
    RUN(test_run_start_misses_are_reported_beside_the_bar);
    RUN(test_a_return_phase_the_script_skipped_has_only_skip_bars);
    osfile_test_remove_dir(out_dir);
    free(out_dir);
    return test_report();
}
