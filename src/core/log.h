/*
 * Logging. The core formats messages and hands them to one installed sink;
 * the platform's sink (src/platform/log_sink.c) writes stderr and
 * $XDG_STATE_HOME/bigscreen/bigscreen.log. Before a sink is installed,
 * messages go to stderr.
 */
#ifndef BS_LOG_H
#define BS_LOG_H

#include <stdbool.h>

#include "core/util.h"

typedef enum bs_log_level {
    BS_LOG_ERROR,
    BS_LOG_WARN,
    BS_LOG_INFO,
    BS_LOG_DEBUG,
} bs_log_level;

typedef void (*bs_log_sink_fn)(void *self, bs_log_level level, const char *module, const char *message);

void bs_log_set_sink(bs_log_sink_fn sink, void *self);
void bs_log_set_level(bs_log_level level);
bool bs_log_enabled(bs_log_level level);

void bs_log(bs_log_level level, const char *module, const char *fmt, ...) BS_PRINTF(3, 4);

const char *bs_log_level_name(bs_log_level level);
/* Accepts "error", "warn", "info", "debug". */
bool bs_log_level_parse(const char *name, bs_log_level *out);

#define BS_LOG_E(module, ...) bs_log(BS_LOG_ERROR, module, __VA_ARGS__)
#define BS_LOG_W(module, ...) bs_log(BS_LOG_WARN, module, __VA_ARGS__)
#define BS_LOG_I(module, ...) bs_log(BS_LOG_INFO, module, __VA_ARGS__)
#define BS_LOG_D(module, ...) bs_log(BS_LOG_DEBUG, module, __VA_ARGS__)

#endif
