/* Duration strings from the config: "90s", "15m", "1h30m", "5.5s", "3d". */
#ifndef BS_DURATION_H
#define BS_DURATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One or more <number><unit> parts, units ms, s, m, h, d. Numbers may have
 * a fraction ("5.5s"). Returns false for anything else, including a bare
 * number with no unit. */
bool bs_duration_parse(const char *text, int64_t *out_ms);

/* Formats as the shortest exact string ("15m", "1h30m", "5.5s"). */
void bs_duration_format(int64_t ms, char *buf, size_t size);

#endif
