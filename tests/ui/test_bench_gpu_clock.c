/* The bench's GPU clock reader through the OS's own code (bench_os_*.c and
 * bench_nvml.c; tickets 251, 252), for an NVIDIA GL with no GL context:
 * on Windows it loads System32's nvml.dll (none under Wine: the n/a path),
 * on Linux it finds the NVIDIA card by its PCI vendor and opens
 * libnvidia-ml.so.1 when there is one. Either way the clock is a plausible
 * reading or -1 (the report's n/a), never anything else, and nothing
 * crashes or blocks. Only winbox confirms a real Windows reading. */
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "../test.h"
#include "core/log.h"
#include "ui/bench_os.h"

static char last[256];
static void sink(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self, (void)level;
    if (!strcmp(module, "bench")) {
        snprintf(last, sizeof last, "%s", message);
        fprintf(stderr, "  [bench] %s\n", message);
    }
}

static void test_an_nvidia_gl_gets_its_clock_or_na(void)
{
    bs_log_set_sink(sink, NULL);
    bs_bench_os_gpu_select("NVIDIA Corporation", "NVIDIA GeForce GTX 9xx/PCIe/SSE2");
    double mhz = -1, max = -1;
    for (int i = 0; i < 100 && mhz <= 0; i++) { /* NVML opens on its own thread */
        mhz = bs_bench_os_gpu_mhz(&max);
        if (mhz <= 0)
            SDL_Delay(20);
    }
    fprintf(stderr, "  clock %.0f MHz of %.0f (%s)\n", mhz, max, mhz > 0 ? "read" : "n/a");
    CHECK(mhz == -1 || (mhz >= 50 && mhz <= 5000));
    CHECK(mhz == -1 || max >= mhz);
    CHECK(last[0] != 0); /* it said which */
    /* The report names NVML only when it loaded and answered (ticket 252). */
    const char *source = bs_bench_os_gpu_clock_source();
    fprintf(stderr, "  source: %s\n", source);
    CHECK(!strcmp(source, mhz > 0 ? "NVML" : "n/a"));
}

int main(void)
{
    RUN(test_an_nvidia_gl_gets_its_clock_or_na);
    return test_report();
}
