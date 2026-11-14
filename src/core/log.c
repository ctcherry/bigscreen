#include "core/log.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const level_names[] = {"error", "warn", "info", "debug"};

/* Atomic: the loop sets it at Try again while workers log (XC-13). The
 * sink is set once at start-up, before any worker runs. */
static atomic_int current_level = BS_LOG_INFO;
static bs_log_sink_fn current_sink;
static void *current_sink_self;

void bs_log_set_sink(bs_log_sink_fn sink, void *self)
{
    current_sink = sink;
    current_sink_self = self;
}

void bs_log_set_level(bs_log_level level) { atomic_store_explicit(&current_level, (int)level, memory_order_relaxed); }

bool bs_log_enabled(bs_log_level level)
{
    return (int)level <= atomic_load_explicit(&current_level, memory_order_relaxed);
}

const char *bs_log_level_name(bs_log_level level) { return level_names[level]; }

bool bs_log_level_parse(const char *name, bs_log_level *out)
{
    for (size_t i = 0; i < sizeof level_names / sizeof level_names[0]; i++) {
        if (strcmp(name, level_names[i]) == 0) {
            *out = (bs_log_level)i;
            return true;
        }
    }
    return false;
}

void bs_log(bs_log_level level, const char *module, const char *fmt, ...)
{
    if (!bs_log_enabled(level))
        return;
    va_list ap;
    va_start(ap, fmt);
    char *message = bs_xvasprintf(fmt, ap);
    va_end(ap);
    if (current_sink)
        current_sink(current_sink_self, level, module, message);
    else
        fprintf(stderr, "bigscreen %s %s: %s\n", level_names[level], module, message);
    free(message);
}
