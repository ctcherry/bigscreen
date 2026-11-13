#include "core/duration.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const struct {
    const char *name;
    int64_t ms;
} units[] = {
    /* "ms" before "m" so the longer suffix wins. */
    {"ms", 1},
    {"s", 1000},
    {"m", 60 * 1000},
    {"h", 60 * 60 * 1000},
    {"d", 24 * 60 * 60 * 1000},
};

bool bs_duration_parse(const char *text, int64_t *out_ms)
{
    const char *p = text;
    int64_t total = 0;
    bool any = false;
    while (*p) {
        /* Integer and optional fraction, parsed by hand to stay exact. */
        if (!isdigit((unsigned char)*p))
            return false;
        int64_t whole = 0;
        while (isdigit((unsigned char)*p)) {
            whole = whole * 10 + (*p++ - '0');
            if (whole > 1000000000)
                return false;
        }
        int64_t frac = 0, frac_div = 1;
        if (*p == '.') {
            p++;
            if (!isdigit((unsigned char)*p))
                return false;
            while (isdigit((unsigned char)*p)) {
                if (frac_div < 1000000) {
                    frac = frac * 10 + (*p - '0');
                    frac_div *= 10;
                }
                p++;
            }
        }
        size_t u = 0;
        for (; u < sizeof units / sizeof units[0]; u++)
            if (strncmp(p, units[u].name, strlen(units[u].name)) == 0)
                break;
        if (u == sizeof units / sizeof units[0])
            return false;
        p += strlen(units[u].name);
        int64_t part = whole * units[u].ms + frac * units[u].ms / frac_div;
        total = total > INT64_MAX - part ? INT64_MAX : total + part; /* saturate */
        any = true;
    }
    if (!any)
        return false;
    *out_ms = total;
    return true;
}

void bs_duration_format(int64_t ms, char *buf, size_t size)
{
    if (ms == 0) {
        snprintf(buf, size, "0s");
        return;
    }
    if (ms < 60 * 1000 && ms % 1000 != 0) {
        if (ms < 1000)
            snprintf(buf, size, "%lldms", (long long)ms);
        else
            snprintf(buf, size, "%gs", (double)ms / 1000.0);
        return;
    }
    size_t used = 0;
    buf[0] = '\0';
    for (int u = (int)(sizeof units / sizeof units[0]) - 1; u >= 0 && ms > 0; u--) {
        int64_t n = ms / units[u].ms;
        if (n == 0)
            continue;
        int w = snprintf(buf + used, used < size ? size - used : 0, "%lld%s", (long long)n,
                         units[u].name);
        used += (size_t)w;
        ms -= n * units[u].ms;
    }
}
