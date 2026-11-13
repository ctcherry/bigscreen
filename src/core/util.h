/* Small string and memory helpers shared by the core. */
#ifndef BS_UTIL_H
#define BS_UTIL_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "compat.h"

/* Allocation helpers abort on out-of-memory; there is no sensible recovery. */
void *bs_xmalloc(size_t size);
void *bs_xcalloc(size_t count, size_t size);
void *bs_xrealloc(void *ptr, size_t size);
char *bs_xstrdup(const char *s);
char *bs_xstrndup(const char *s, size_t n);
char *bs_xasprintf(const char *fmt, ...) BS_PRINTF(1, 2);
char *bs_xvasprintf(const char *fmt, va_list ap) BS_PRINTF(1, 0);

/* Seconds since the epoch for a UTC broken-down time, like timegm(): out of
 * range fields (Feb 31, second 60) roll over. Does not modify tm. */
int64_t bs_timegm(const struct tm *tm);
/* The UTC broken-down time for secs, like gmtime_r(). False only when the
 * year does not fit in an int. */
bool bs_gmtime(int64_t secs, struct tm *out);

/* ASCII-only case-insensitive compares: only 'A'-'Z' fold, no locale. */
int bs_strcasecmp(const char *a, const char *b);
int bs_strncasecmp(const char *a, const char *b, size_t n);
/* The first case-insensitive match of needle in haystack, or NULL. */
char *bs_strcasestr(const char *haystack, const char *needle);

/* `url` with any userinfo ("user:password@") removed, for showing in a message
 * or a log line. The one helper for every place a configured URL is shown.
 * Free it. */
char *bs_url_display(const char *url);

/* A fast 64-bit hash of `len` bytes (FNV-1a taken 8 bytes at a time, with a
 * shift-xor after each multiply; the tail byte by byte). Tells a reply body
 * from the last one; not a security hash. */
uint64_t bs_hash64(const void *data, size_t len);

/*
 * Paths in the core are UTF-8 with '/' separators on every OS (ADR 0012).
 * The style says how roots are spelled: posix has "/", windows has drive
 * roots "C:/" and UNC roots "//server/share". The windows style also takes
 * a backslash as a separator on input. The host's style is the fs port's
 * path_style (ports.h).
 */
typedef enum bs_path_style {
    BS_PATH_POSIX,
    BS_PATH_WINDOWS,
} bs_path_style;

/* Length of the root: "/" (1), "C:/" (3), "//server/share" (14 for that
 * text), or 0 when there is none. Under windows, a rootless "/foo" has root
 * "/" and a drive-relative "C:foo" has root "C:"; neither is absolute. */
size_t bs_path_root_len(bs_path_style style, const char *path);
/* Fully qualified: "/x" (posix); "C:/x" or "//server/share/x" (windows). */
bool bs_path_is_absolute(bs_path_style style, const char *path);
/* Joins two path parts with exactly one '/'. */
char *bs_path_join(bs_path_style style, const char *dir, const char *name);
/* The directory part of a path ("." when there is none). Never strips the
 * root: the dirname of "C:/x" is "C:/". */
char *bs_path_dirname(bs_path_style style, const char *path);
/* A path a person wrote (config, command line) in the core's form: under
 * windows, each backslash becomes '/'. The identity under posix. Free it. */
char *bs_path_internal(bs_path_style style, const char *path);
/* A path as a person reads it: under windows, '/' becomes a backslash.
 * The identity under posix. Free it. */
char *bs_path_display(bs_path_style style, const char *path);

/* Append-only growable array of pointers. */
typedef struct bs_ptr_list {
    void **items;
    size_t count;
    size_t cap;
} bs_ptr_list;

void bs_ptr_list_push(bs_ptr_list *list, void *item);
/* Frees every item with free_fn (if not NULL), then the array. */
void bs_ptr_list_clear(bs_ptr_list *list, void (*free_fn)(void *));

#endif
