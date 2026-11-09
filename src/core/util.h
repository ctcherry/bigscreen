/* Small string and memory helpers shared by the core. */
#ifndef BS_UTIL_H
#define BS_UTIL_H

#include <stdarg.h>
#include <stddef.h>

#if defined(__GNUC__)
#define BS_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define BS_PRINTF(fmt, args)
#endif

/* Allocation helpers abort on out-of-memory; there is no sensible recovery. */
void *bs_xmalloc(size_t size);
void *bs_xcalloc(size_t count, size_t size);
void *bs_xrealloc(void *ptr, size_t size);
char *bs_xstrdup(const char *s);
char *bs_xstrndup(const char *s, size_t n);
char *bs_xasprintf(const char *fmt, ...) BS_PRINTF(1, 2);
char *bs_xvasprintf(const char *fmt, va_list ap) BS_PRINTF(1, 0);

/* Joins two path parts with exactly one '/'. */
char *bs_path_join(const char *dir, const char *name);
/* The directory part of a path ("." when there is none). */
char *bs_path_dirname(const char *path);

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
