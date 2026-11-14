/* The bench's NVIDIA clock reader; see bench_nvml.h. */
#include "ui/bench_nvml.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

#include "core/log.h"
#include "ui/bench_rules.h"
#include "ui/dynlib.h"

typedef int (*nvml_void_fn)(void);
typedef int (*nvml_count_fn)(unsigned *);
typedef int (*nvml_by_index_fn)(unsigned, void **);
typedef int (*nvml_by_bus_fn)(const char *, void **);
typedef int (*nvml_clock_fn)(void *, int, unsigned *);
#define NVML_CLOCK_GRAPHICS 0

static struct {
    pthread_mutex_t lock;
    pthread_cond_t ask;
    bool asked;
    bs_bench_nvml_opener open;
    char bus[32];
    bool have_bus;
    unsigned gl_vendor;
    _Atomic double mhz, max;
} nv = {.lock = PTHREAD_MUTEX_INITIALIZER, .ask = PTHREAD_COND_INITIALIZER, .mhz = -1, .max = -1};

static void *nvml_main(void *arg)
{
    (void)arg;
    char why[160] = "";
    void *lib = nv.open(why, sizeof why);
    if (!lib) {
        BS_LOG_I("bench", "GPU clock n/a: NVML %s", why);
        return NULL;
    }
    nvml_void_fn init = (nvml_void_fn)bs_dynlib_sym(lib, "nvmlInit_v2");
    nvml_count_fn count = (nvml_count_fn)bs_dynlib_sym(lib, "nvmlDeviceGetCount_v2");
    nvml_by_index_fn by_index = (nvml_by_index_fn)bs_dynlib_sym(lib, "nvmlDeviceGetHandleByIndex_v2");
    nvml_by_bus_fn by_bus = (nvml_by_bus_fn)bs_dynlib_sym(lib, "nvmlDeviceGetHandleByPciBusId_v2");
    nvml_clock_fn clock = (nvml_clock_fn)bs_dynlib_sym(lib, "nvmlDeviceGetClockInfo");
    nvml_clock_fn max_clock = (nvml_clock_fn)bs_dynlib_sym(lib, "nvmlDeviceGetMaxClockInfo");
    unsigned n = 0, top = 0, now = 0;
    void *dev = NULL;
    if (!init || !count || !by_index || !by_bus || !clock || !max_clock || init() != 0 || count(&n) != 0) {
        BS_LOG_I("bench", "GPU clock n/a: NVML didn't start");
        return NULL;
    }
    bs_bench_nvml_pick pick = bs_bench_nvml_device(nv.have_bus, nv.gl_vendor, n);
    int got = pick == BS_BENCH_NVML_BY_BUS        ? by_bus(nv.bus, &dev)
              : pick == BS_BENCH_NVML_ONLY_DEVICE ? by_index(0, &dev)
                                                  : -1;
    if (got != 0 || max_clock(dev, NVML_CLOCK_GRAPHICS, &top) != 0 || clock(dev, NVML_CLOCK_GRAPHICS, &now) != 0) {
        BS_LOG_I("bench", "GPU clock n/a: NVML has %u device%s and %s", n, n == 1 ? "" : "s",
                 pick == BS_BENCH_NVML_NONE ? "which one draws isn't known" : "it didn't answer for it");
        return NULL;
    }
    atomic_store(&nv.max, (double)top);
    atomic_store(&nv.mhz, (double)now);
    BS_LOG_I("bench", "GPU clock from NVML (%s), top %u MHz", nv.have_bus ? nv.bus : "its only device", top);
    for (;;) {
        pthread_mutex_lock(&nv.lock);
        while (!nv.asked)
            pthread_cond_wait(&nv.ask, &nv.lock);
        nv.asked = false;
        pthread_mutex_unlock(&nv.lock);
        if (clock(dev, NVML_CLOCK_GRAPHICS, &now) == 0)
            atomic_store(&nv.mhz, (double)now);
    }
    return NULL;
}

bool bs_bench_nvml_start(bs_bench_nvml_opener open, const char *bus, unsigned gl_vendor)
{
    nv.open = open;
    nv.have_bus = bus && *bus;
    snprintf(nv.bus, sizeof nv.bus, "%s", nv.have_bus ? bus : "");
    nv.gl_vendor = gl_vendor;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    bool ok = pthread_create(&t, &a, nvml_main, NULL) == 0;
    pthread_attr_destroy(&a);
    return ok;
}

bool bs_bench_nvml_reading(void) { return atomic_load(&nv.max) > 0; }

double bs_bench_nvml_mhz(double *max_mhz)
{
    pthread_mutex_lock(&nv.lock);
    nv.asked = true;
    pthread_cond_signal(&nv.ask);
    pthread_mutex_unlock(&nv.lock);
    *max_mhz = atomic_load(&nv.max);
    return atomic_load(&nv.mhz);
}
