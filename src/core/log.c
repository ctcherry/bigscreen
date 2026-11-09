#include "core/log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const level_names[] = {"error", "warn", "info", "debug"};

static bs_log_level current_level = BS_LOG_INFO;
static bs_log_sink_fn current_sink;
static void *current_sink_self;

void bs_log_set_sink(bs_log_sink_fn sink, void *self)
{
    current_sink = sink;
    current_sink_self = self;
}

void bs_log_set_level(bs_log_level level) { current_level = level; }

bool bs_log_enabled(bs_log_level level) { return level <= current_level; }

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
