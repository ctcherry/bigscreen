#include "core/diag.h"

#include <stdarg.h>
#include <stdlib.h>

void bs_diags_add(bs_diags *diags, bs_severity severity, const char *key, int line,
                  const char *fmt, ...)
{
    if (diags->count == diags->cap) {
        diags->cap = diags->cap ? diags->cap * 2 : 8;
        diags->items = bs_xrealloc(diags->items, diags->cap * sizeof *diags->items);
    }
    va_list ap;
    va_start(ap, fmt);
    diags->items[diags->count++] = (bs_diag){
        .severity = severity,
        .key = bs_xstrdup(key),
        .line = line,
        .message = bs_xvasprintf(fmt, ap),
    };
    va_end(ap);
}

size_t bs_diags_count(const bs_diags *diags, bs_severity severity)
{
    size_t n = 0;
    for (size_t i = 0; i < diags->count; i++)
        if (diags->items[i].severity == severity)
            n++;
    return n;
}

void bs_diags_clear(bs_diags *diags)
{
    for (size_t i = 0; i < diags->count; i++) {
        free(diags->items[i].key);
        free(diags->items[i].message);
    }
    free(diags->items);
    *diags = (bs_diags){0};
}
