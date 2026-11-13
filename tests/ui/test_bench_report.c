/* The bench's report from a fixed, made-up run (src/ui/bench_testing.h;
 * ticket 93): the text and the JSON must stay what they were before the
 * report was split out of bench.c. The copies kept in tests/fixtures/bench/
 * were written by the code before the split; a change to the numbers shows
 * here as a difference.
 *
 * BIGSCREEN_BENCH_GOLDEN_WRITE=<dir> writes this build's (normalised)
 * report there instead of comparing, to make new copies on purpose. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "ui/bench.h"
#include "ui/bench_os.h"
#include "ui/bench_testing.h"
#include "ui/cold_start.h"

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
    snprintf(json_path, sizeof json_path, "%s/bench-report-test.json", BENCH_OUT_DIR);
    snprintf(text_path, sizeof text_path, "%s/bench-report-test.txt", BENCH_OUT_DIR);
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
        snprintf(p, sizeof p, "%s/report.txt", BENCH_GOLDEN_DIR);
        char *want_text = slurp(p);
        snprintf(p, sizeof p, "%s/report.json", BENCH_GOLDEN_DIR);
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

int main(void)
{
    RUN(test_the_report_of_a_fixed_run_is_unchanged);
    return test_report();
}
