/*
 * For tests only (tests/ui/test_bench_report.c; ticket 93): a bench whose
 * measurements are a fixed, made-up run, so the report it writes (the text
 * and the JSON) can be compared with a copy kept from before a change to
 * how the report is made. Needs no window, GL or OS: nothing in it is
 * measured.
 */
#ifndef BS_UI_BENCH_TESTING_H
#define BS_UI_BENCH_TESTING_H

#include <stdbool.h>
#include <stdio.h>

typedef struct bs_bench bs_bench;

/* The fixed run; its JSON goes to `json_path`. Free with bs_bench_destroy. */
bs_bench *bs_bench_fixture(const char *json_path);
/* bs_bench_finish with the text report written to `out` instead of stdout. */
bool bs_bench_finish_to(bs_bench *b, const char *backend, const char *gl_renderer, int fb_w, int fb_h, FILE *out);

#endif
