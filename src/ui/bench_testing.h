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
#include <stddef.h>
#include <stdio.h>

#include "ui/bench_rules.h"

typedef struct bs_bench bs_bench;

/* The fixed run; its JSON goes to `json_path`. Free with bs_bench_destroy. */
bs_bench *bs_bench_fixture(const char *json_path);
/* bs_bench_finish with the text report written to `out` instead of stdout. */
bool bs_bench_finish_to(bs_bench *b, const char *backend, const char *gl_renderer, int fb_w, int fb_h, FILE *out);

/* For driving the frame hooks (bs_bench_frame_begin/_end, bs_bench_swapped,
 * bs_bench_presented) with no GL (Codex UX5): a bench outside any phase that
 * keeps trace rows and presentation records. Free with bs_bench_destroy. */
bs_bench *bs_bench_hooks_fixture(void);
/* Its timer queries are answered by `result` instead of GL: true with the
 * GPU time in *ms once the query of the frame (its trace row) is done. */
void bs_bench_fake_queries(bs_bench *b, bool (*result)(void *ctx, long frame, double *ms), void *ctx);
/* The trace rows so far, a row's GPU time (-1 none), and the presentation
 * records. */
size_t bs_bench_rows(const bs_bench *b);
double bs_bench_row_gpu(const bs_bench *b, size_t frame);
const bs_bench_present *bs_bench_presents(const bs_bench *b, size_t *n);

#endif
