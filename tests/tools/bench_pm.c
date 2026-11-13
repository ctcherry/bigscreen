/* Benchmark: Path Mapping, 30,000 calls over four rules (best of five), the
 * shape of a library scan. CPU time; compare the ratio against another
 * commit in the same session. usage: bench_pm. */
#include <stdio.h>
#include <stdlib.h>

#include "bench.h"
#include "core/path_map.h"

int main(void)
{
    bs_path_rule four[] = {{.from = (char *)"/data/tv", .to = (char *)"/mnt/nas/tv"},
                           {.from = (char *)"/data/movies", .to = (char *)"/mnt/nas/movies"},
                           {.from = (char *)"D:\\Anime", .to = (char *)"/mnt/nas/anime"},
                           {.from = (char *)"\\\\nas\\kids", .to = (char *)"/mnt/nas/kids"}};
    double best = 1e9;
    size_t mapped = 0;
    for (int r = 0; r < 5; r++) {
        double t0 = bench_cpu_ms();
        for (int i = 0; i < 30000; i++) {
            char p[128];
            snprintf(p, sizeof p, "/data/tv/Some Series %d/Season 01/Some Series - S01E%02d - Title.mkv", i % 600,
                     i % 40);
            char *x = bs_path_map(four, 4, BS_SOURCE_SONARR, p, NULL);
            mapped += x != NULL;
            free(x);
        }
        double t = bench_cpu_ms() - t0;
        if (t < best)
            best = t;
    }
    printf("bench_pm: 30000 calls, 4 rules, %zu mapped, best %.1f ms (%.2f us each)\n", mapped / 5, best, best / 30);
    return 0;
}
