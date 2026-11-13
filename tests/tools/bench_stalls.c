/* Runs D-stalls' benchmarks (bench.h), each in a new temp folder. With an
 * argument, only the bench of that name ("home"). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/harness_os.h"
#include "bench.h"
#include "core/log.h"

static void quiet(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self;
    if (level <= BS_LOG_WARN)
        fprintf(stderr, "%s: %s\n", module, message);
}

static const struct {
    const char *name;
    void (*run)(const char *dir);
} benches[] = {
    {"home", bench_home},
};

int main(int argc, char **argv)
{
    bs_log_set_sink(quiet, NULL);
    for (size_t i = 0; i < sizeof benches / sizeof benches[0]; i++) {
        if (argc > 1 && strcmp(argv[1], benches[i].name) != 0)
            continue;
        char *dir = harness_os_temp_root();
        benches[i].run(dir);
        harness_os_remove_tree(dir);
        free(dir);
    }
    return 0;
}
