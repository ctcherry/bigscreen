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
/* A number field as an integer, 0 when absent. */
int64_t bs_json_int(yyjson_val *obj, const char *key);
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
