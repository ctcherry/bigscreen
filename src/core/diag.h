/*
 * Diagnostics: errors and warnings that name a config key (or file) and say
 * in one sentence how to fix it. Used by Config and the startup checks; the
 * same sentences go to the log, to `--check` and to the Error page.
 */
#ifndef BS_DIAG_H
#define BS_DIAG_H

#include <stddef.h>

#include "core/util.h"

typedef enum bs_severity {
    BS_WARNING,
    BS_ERROR,
} bs_severity;

typedef struct bs_diag {
    bs_severity severity;
    char *key;     /* "sonarr.url", "path_map[2].to", or "" for the file */
    int line;      /* 1-based line in the config file, 0 if unknown */
    char *message; /* one sentence naming the key, plus the fix */
} bs_diag;

typedef struct bs_diags {
    bs_diag *items;
    size_t count;
    size_t cap;
} bs_diags;

void bs_diags_add(bs_diags *diags, bs_severity severity, const char *key, int line,
                  const char *fmt, ...) BS_PRINTF(5, 6);
size_t bs_diags_count(const bs_diags *diags, bs_severity severity);
void bs_diags_clear(bs_diags *diags);

#endif
