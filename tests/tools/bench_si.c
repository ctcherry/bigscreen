/* Benchmark: the Search Index build over 3,000 Movies (four alternate titles
 * and an original title each) and 600 Series (two alternate titles each).
 * Prints the best of five whole builds and, where the sliced builder exists,
 * the same build in slices of 100 Titles with its worst slice. Thread CPU
 * time, so a busy machine moves the ratio less than the wall time.
 * usage: bench_si <scratch dir>. */
#include "gen.h"

#include <time.h>

/* Thread CPU time in ms (POSIX). */
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

#include "core/log.h"
#include "core/search_index.h"

static void sink(void *s, bs_log_level l, const char *m, const char *msg)
{
    (void)s;
    if (l <= BS_LOG_WARN)
        fprintf(stderr, "%s: %s\n", m, msg);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: bench_si <scratch dir>\n");
        return 2;
    }
    bs_log_set_sink(sink, NULL);
    sqlite3 *db = gen_open(argv[1]);
    gen_fill(db, 3000, 600, 4, false);
    double best = 1e9;
    for (int r = 0; r < 5; r++) {
        double t0 = now_ms();
        bs_search_index *index = bs_search_index_build(db);
        double dt = now_ms() - t0;
        if (dt < best)
            best = dt;
        if (bs_search_index_title_count(index) != 3600) {
            fprintf(stderr, "expected 3600 Titles, got %zu\n", bs_search_index_title_count(index));
            return 1;
        }
        bs_search_index_free(index);
    }
    printf("bench_si: 3600 Titles, build %.1f ms\n", best);
#ifdef BENCH_SI_BUILDER
    double total_best = 1e9, worst = 0;
    for (int r = 0; r < 5; r++) {
        bs_search_builder *b = bs_search_builder_new();
        double total = 0, worst_here = 0;
        bool more = true;
        while (more) {
            double t0 = now_ms();
            more = bs_search_builder_step(b, db, 100);
            double dt = now_ms() - t0;
            total += dt;
            if (dt > worst_here)
                worst_here = dt;
        }
        bs_search_index_free(bs_search_builder_finish(b));
        if (total < total_best) {
            total_best = total;
            worst = worst_here;
        }
    }
    printf("bench_si: slices of 100 Titles, total %.1f ms, worst slice %.2f ms\n", total_best, worst);
#endif
    sqlite3_close(db);
    return 0;
}
