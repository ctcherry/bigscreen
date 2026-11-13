/* bs_home_rows_load at the reviewers' sizes (D-stalls step 2): 2,000
 * Movies and 300 Series, and 3,000 Movies and 600 Series, 40 Episodes
 * each, every row full. Best and median of 9 loads. */
#include <stdio.h>
#include <stdlib.h>

#include "bench.h"
#include "core/home_rules.h"
#include "gen.h"

static int compare_ms(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

void bench_home(const char *dir)
{
    static const int sizes[][2] = {{2000, 300}, {3000, 600}};
    enum { ROUNDS = 9 };
    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        rng_state = 88172645463325252ULL;
        sqlite3 *db = gen_open(dir);
        gen_fill(db, sizes[k][0], sizes[k][1], 40, false);
        double ms[ROUNDS];
        bs_home_rows rows = {0};
        for (int round = 0; round < ROUNDS; round++) {
            bs_home_rows_clear(&rows);
            double t0 = bench_cpu_ms();
            if (!bs_home_rows_load(db, NOW_MS, 3 * DAY, &rows))
                fprintf(stderr, "bs_home_rows_load failed\n");
            ms[round] = bench_cpu_ms() - t0;
        }
        qsort(ms, ROUNDS, sizeof ms[0], compare_ms);
        printf("bs_home_rows_load %d Movies, %d Series x 40: best %.2f ms, median %.2f ms (rows %zu/%zu/%zu/%zu)\n",
               sizes[k][0], sizes[k][1], ms[0], ms[ROUNDS / 2], rows.rows[0].count, rows.rows[1].count,
               rows.rows[2].count, rows.rows[3].count);
        fflush(stdout);
        bs_home_rows_clear(&rows);
        sqlite3_close(db);
    }
}
