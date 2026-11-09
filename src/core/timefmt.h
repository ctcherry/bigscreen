/* Parsing the timestamps Catalog Sources send. Pure: no clock involved. */
#ifndef BS_TIMEFMT_H
#define BS_TIMEFMT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ISO 8601 as Sonarr/Radarr write it: "2024-03-01T18:22:05Z", with
 * optional fractional seconds and an optional "+hh:mm"/"-hh:mm" offset (no
 * zone means UTC). Sets *out to Unix epoch milliseconds. */
bool bs_parse_iso8601_ms(const char *text, int64_t *out);

/* A position as a clock: "1:12:40", or "12:40" under an hour (seconds
 * rounded down). */
void bs_format_position(int64_t ms, char *buf, size_t size);

#endif
