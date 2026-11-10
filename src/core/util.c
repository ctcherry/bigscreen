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

static bool is_sep(bs_path_style style, char c)
{
    return c == '/' || (style == BS_PATH_WINDOWS && c == '\\');
}

static bool is_drive_letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

size_t bs_path_root_len(bs_path_style style, const char *path)
{
    if (style == BS_PATH_POSIX)
        return path[0] == '/' ? 1 : 0;
    if (is_drive_letter(path[0]) && path[1] == ':')
        return is_sep(style, path[2]) ? 3 : 2;
    if (is_sep(style, path[0]) && is_sep(style, path[1])) {
        /* UNC: the root runs through the server and share names. */
        size_t n = 2;
        for (int part = 0; part < 2; part++) {
            if (part == 1 && is_sep(style, path[n]))
                n++;
            while (path[n] && !is_sep(style, path[n]))
                n++;
        }
        return n;
    }
    return is_sep(style, path[0]) ? 1 : 0;
}

bool bs_path_is_absolute(bs_path_style style, const char *path)
{
    if (style == BS_PATH_POSIX)
        return path[0] == '/';
    if (is_drive_letter(path[0]) && path[1] == ':')
        return is_sep(style, path[2]);
    if (!is_sep(style, path[0]) || !is_sep(style, path[1]))
        return false;
    /* "//server/share": both names must be there. */
    const char *server = path + 2;
    size_t server_len = 0;
    while (server[server_len] && !is_sep(style, server[server_len]))
        server_len++;
    const char *share = server + server_len;
    return server_len > 0 && is_sep(style, share[0]) && share[1] && !is_sep(style, share[1]);
}

char *bs_path_join(bs_path_style style, const char *dir, const char *name)
{
    size_t root = bs_path_root_len(style, dir);
    size_t n = strlen(dir);
    while (n > 1 && n > root && is_sep(style, dir[n - 1]))
        n--;
    while (is_sep(style, *name))
        name++;
    /* A root such as "/" or "C:/" already ends in its separator. */
    const char *sep = n > 0 && n == root && is_sep(style, dir[n - 1]) ? "" : "/";
    return bs_xasprintf("%.*s%s%s", (int)n, dir, sep, name);
}

char *bs_path_dirname(bs_path_style style, const char *path)
{
    size_t root = bs_path_root_len(style, path);
    size_t last = strlen(path);
    while (last > root && !is_sep(style, path[last - 1]))
        last--;
    if (last > root)
        return bs_xstrndup(path, last - 1 > root ? last - 1 : root);
    return root ? bs_xstrndup(path, root) : bs_xstrdup(".");
}

static char *swap_char(bs_path_style style, const char *path, char from, char to)
{
    char *out = bs_xstrdup(path);
    if (style == BS_PATH_WINDOWS)
        for (char *p = out; *p; p++)
            if (*p == from)
                *p = to;
    return out;
}

char *bs_path_internal(bs_path_style style, const char *path) { return swap_char(style, path, '\\', '/'); }
char *bs_path_display(bs_path_style style, const char *path) { return swap_char(style, path, '/', '\\'); }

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
