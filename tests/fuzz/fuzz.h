/*
 * Shared by the libFuzzer targets (tests/fuzz/, code-review ticket 63):
 * the entry point's prototype and a log sink that drops everything, so a
 * parser's warnings don't flood the fuzzer's output.
 */
#ifndef BS_FUZZ_H
#define BS_FUZZ_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static inline void bs_fuzz_drop_log(void *self, bs_log_level level, const char *module, const char *message)
{
    (void)self, (void)level, (void)module, (void)message;
}

static inline void bs_fuzz_quiet(void)
{
    static int done;
    if (!done) {
        bs_log_set_sink(bs_fuzz_drop_log, NULL);
        done = 1;
    }
}

/* The input as a NUL-terminated string (malloc'd), for the parsers that
 * take C text. */
static inline char *bs_fuzz_text(const uint8_t *data, size_t size)
{
    char *s = malloc(size + 1);
    if (!s)
        abort();
    if (size)
        memcpy(s, data, size);
    s[size] = '\0';
    return s;
}

#endif
