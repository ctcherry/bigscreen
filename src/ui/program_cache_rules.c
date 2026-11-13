/* Which saved GL programs to delete; see program_cache_rules.h. */
#include "ui/program_cache_rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void bs_program_file_name(uint64_t set, uint64_t key, char *buf, size_t size)
{
    snprintf(buf, size, "%016llx-%016llx.bin", (unsigned long long)set, (unsigned long long)key);
}

static bool ends_with(const char *s, const char *tail)
{
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && strcmp(s + n - t, tail) == 0;
}

static bool hex16(const char *s)
{
    for (int i = 0; i < 16; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
            return false;
    return true;
}

/* "<set>-<16 hex>.bin" for this set. */
static bool current(const char *name, const char *prefix)
{
    return strlen(name) == 37 && strncmp(name, prefix, 17) == 0 && hex16(name + 17) &&
           strcmp(name + 33, ".bin") == 0;
}

size_t bs_program_cache_stale(const bs_program_file *files, size_t n, uint64_t set, size_t cap, bool *remove)
{
    char prefix[24];
    snprintf(prefix, sizeof prefix, "%016llx-", (unsigned long long)set);
    size_t marked = 0, kept = 0;
    for (size_t i = 0; i < n; i++) {
        remove[i] = false;
        if (!ends_with(files[i].name, ".bin"))
            continue;
        if (current(files[i].name, prefix))
            kept++;
        else
            remove[i] = true, marked++;
    }
    /* Over the cap: the oldest current files, one at a time (a handful). */
    while (kept > cap) {
        size_t oldest = n;
        for (size_t i = 0; i < n; i++)
            if (!remove[i] && current(files[i].name, prefix) &&
                (oldest == n || files[i].mtime < files[oldest].mtime))
                oldest = i;
        remove[oldest] = true;
        marked++;
        kept--;
    }
    return marked;
}

uint64_t bs_program_hash(uint64_t h, const char *s)
{
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++)
        h = (h ^ *p) * 1099511628211ull;
    return (h ^ 0xff) * 1099511628211ull; /* a separator */
}
