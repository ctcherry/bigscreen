#include "core/util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *check(void *p)
{
    if (!p) {
        fputs("bigscreen: out of memory\n", stderr);
        abort();
    }
    return p;
}

void *bs_xmalloc(size_t size) { return check(malloc(size ? size : 1)); }
void *bs_xcalloc(size_t count, size_t size) { return check(calloc(count ? count : 1, size ? size : 1)); }
void *bs_xrealloc(void *ptr, size_t size) { return check(realloc(ptr, size ? size : 1)); }
char *bs_xstrdup(const char *s) { return check(strdup(s ? s : "")); }
char *bs_xstrndup(const char *s, size_t n) { return check(strndup(s ? s : "", n)); }

char *bs_xvasprintf(const char *fmt, va_list ap)
{
    char *out = NULL;
    if (vasprintf(&out, fmt, ap) < 0)
        check(NULL);
    return out;
}

char *bs_xasprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *out = bs_xvasprintf(fmt, ap);
    va_end(ap);
    return out;
}

char *bs_path_join(const char *dir, const char *name)
{
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/')
        n--;
    while (*name == '/')
        name++;
    return bs_xasprintf("%.*s/%s", (int)n, dir, name);
}

char *bs_path_dirname(const char *path)
{
    const char *slash = strrchr(path, '/');
    if (!slash)
        return bs_xstrdup(".");
    if (slash == path)
        return bs_xstrdup("/");
    return bs_xstrndup(path, (size_t)(slash - path));
}

void bs_ptr_list_push(bs_ptr_list *list, void *item)
{
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 8;
        list->items = bs_xrealloc(list->items, list->cap * sizeof *list->items);
    }
    list->items[list->count++] = item;
}

void bs_ptr_list_clear(bs_ptr_list *list, void (*free_fn)(void *))
{
    if (free_fn)
        for (size_t i = 0; i < list->count; i++)
            free_fn(list->items[i]);
    free(list->items);
    *list = (bs_ptr_list){0};
}
