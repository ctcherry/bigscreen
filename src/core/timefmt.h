/* Parsing the timestamps Catalog Sources send, and formatting dates for
 * display. Pure: no clock involved (now is passed in). */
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

/* An air date as Sonarr writes it ("2025-01-10", the network's date), for
 * an Episode row: "Jan 10, 2025". False (buf untouched) if it isn't one. */
bool bs_format_air_date(const char *ymd, char *buf, size_t size);
/* The same as "14 Nov" (for "Airs 14 Nov"), with the year added
 * ("14 Nov 2027") when it isn't the year of `now_ms` (wall clock, UTC). */
bool bs_format_day_month(const char *ymd, int64_t now_ms, char *buf, size_t size);
/* How long ago something was, for "as of 2 hours ago": "a moment ago",
 * "5 minutes ago", "1 hour ago", "3 days ago". `ms` is the age. */
void bs_format_age(int64_t ms, char *buf, size_t size);
/* Epoch ms as the ISO 8601 a Catalog Source takes in a query
 * ("2026-11-08T12:00:00Z", whole seconds, rounded down; 21 bytes). */
void bs_format_iso8601(int64_t ms, char *buf, size_t size);

#endif
