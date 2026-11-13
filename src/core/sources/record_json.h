/*
 * Field helpers shared by the record parsers (radarr_movie.c,
 * sonarr_series.c): reading yyjson values the way Sonarr and Radarr write
 * them.
 */
#ifndef BS_SOURCES_RECORD_JSON_H
#define BS_SOURCES_RECORD_JSON_H

#include <stdbool.h>
#include <stdint.h>

#include <yyjson.h>

/* A string field, or NULL. */
const char *bs_json_str(yyjson_val *obj, const char *key);
/* A copy of a non-empty string field, or NULL. */
char *bs_json_dup_nonempty(yyjson_val *obj, const char *key);
/* A number field read as an integer in [lo, hi] (hi at most 2^53). False,
 * with *out untouched, when it is absent, not a number, not a whole number
 * (1.9, 1e300, NaN) or outside the range. */
bool bs_json_int_in(yyjson_val *obj, const char *key, int64_t lo, int64_t hi, int64_t *out);
/* The same, 0 when it is absent or rejected. */
int64_t bs_json_int(yyjson_val *obj, const char *key, int64_t lo, int64_t hi);
/* Ranges for the common fields: ids and sizes, years, runtimes in minutes,
 * Season and episode numbers. */
#define BS_JSON_ID_MAX 9007199254740992LL /* 2^53 */
#define BS_JSON_YEAR_MAX 9999
#define BS_JSON_RUNTIME_MAX 100000
#define BS_JSON_NUMBER_MAX 100000
bool bs_json_bool(yyjson_val *obj, const char *key);
/* A JSON array of the strings in `arr` (or of each element's `field` when
 * the elements are objects); "[]" when there are none. */
char *bs_json_string_array(yyjson_val *arr, const char *field);
/* The value written as compact JSON (malloc'd), "{}" for NULL. */
char *bs_json_write(yyjson_val *val);
/* "/MediaCover/1/poster.jpg?lastWrite=638431" -> "638431"; "" without a
 * query. */
char *bs_json_image_token(const char *url);
/* Reads an images[] array into poster/fanart/clearlogo tokens (each NULL
 * when there's no such image; "clearlogo" and "logo" both count). */
void bs_json_image_tokens(yyjson_val *images, char **poster, char **fanart, char **clearlogo);

#endif
