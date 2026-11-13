/* Benchmark: bs_artwork_catalog_handles over 3,000 Movies and 600 Series
 * (CF-15, design D-stalls step 8). Prints the best of five collections in
 * thread CPU time; compare the ratio against the parent commit in the same
 * session. usage: bench_artwork <scratch dir>. */
#include "gen.h"

#include <time.h>

#include "core/artwork.h"
#include "core/log.h"

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void sink(void *s, bs_log_level l, const char *m, const char *msg)
{
    (void)s;
    if (l <= BS_LOG_WARN)
        fprintf(stderr, "%s: %s\n", m, msg);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: bench_artwork <scratch dir>\n");
        return 2;
    }
    bs_log_set_sink(sink, NULL);
    sqlite3 *db = gen_open(argv[1]);
    gen_fill(db, 3000, 600, 4, false);
    double best = 1e9;
    size_t count = 0;
    for (int r = 0; r < 7; r++) {
        bs_ptr_list handles;
        double t0 = now_ms();
        bs_artwork_catalog_handles(db, &handles);
        double dt = now_ms() - t0;
        if (dt < best)
            best = dt;
        count = handles.count;
        bs_ptr_list_clear(&handles, free);
    }
    printf("bench_artwork: 3600 Titles, %zu handles, collect %.2f ms\n", count, best);
    sqlite3_close(db);
    return 0;
}
