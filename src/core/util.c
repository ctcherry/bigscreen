#include "core/util.h"

#include <limits.h>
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

char *bs_xstrdup(const char *s)
{
    return bs_xstrndup(s, SIZE_MAX);
}

uint64_t bs_hash64(const void *data, size_t len)
{
    const unsigned char *p = data;
    uint64_t h = 0xcbf29ce484222325ull ^ (uint64_t)len;
    while (len >= 8) {
        uint64_t w;
        memcpy(&w, p, 8);
        h = (h ^ w) * 0x100000001b3ull;
        h ^= h >> 29;
        p += 8;
        len -= 8;
    }
    while (len--)
        h = (h ^ *p++) * 0x100000001b3ull;
    return h;
}

char *bs_xstrndup(const char *s, size_t n)
{
    if (!s)
        s = "";
    size_t len = 0;
    while (len < n && s[len])
        len++;
    char *out = bs_xmalloc(len + 1);
    memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

char *bs_xvasprintf(const char *fmt, va_list ap)
{
    va_list sizing;
    va_copy(sizing, ap);
    int len = vsnprintf(NULL, 0, fmt, sizing);
    va_end(sizing);
    if (len < 0)
        check(NULL);
    char *out = bs_xmalloc((size_t)len + 1);
    if (vsnprintf(out, (size_t)len + 1, fmt, ap) != len)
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

/* Floor division and its remainder, for negative days and seconds. */
static int64_t floor_div(int64_t a, int64_t b)
{
    return a / b - (a % b != 0 && (a < 0) != (b < 0));
}

static int64_t floor_mod(int64_t a, int64_t b)
{
    return a - floor_div(a, b) * b;
}

/* Days since 1970-01-01 of a proleptic Gregorian date, month 1..12
 * (Howard Hinnant's days_from_civil). */
static int64_t days_from_civil(int64_t y, int64_t m, int64_t d)
{
    y -= m <= 2;
    int64_t era = floor_div(y, 400);
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* The inverse of days_from_civil. */
static void civil_from_days(int64_t z, int64_t *y, int64_t *m, int64_t *d)
{
    z += 719468;
    int64_t era = floor_div(z, 146097);
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + era * 400 + (*m <= 2);
}

int64_t bs_timegm(const struct tm *tm)
{
    int64_t year = (int64_t)tm->tm_year + 1900 + floor_div(tm->tm_mon, 12);
    int64_t mon = floor_mod(tm->tm_mon, 12) + 1;
    int64_t days = days_from_civil(year, mon, 1) + tm->tm_mday - 1;
    return days * 86400 + (int64_t)tm->tm_hour * 3600 + (int64_t)tm->tm_min * 60 + tm->tm_sec;
}

bool bs_gmtime(int64_t secs, struct tm *out)
{
    int64_t days = floor_div(secs, 86400);
    int64_t rem = floor_mod(secs, 86400);
    int64_t y, m, d;
    civil_from_days(days, &y, &m, &d);
    if (y - 1900 < INT_MIN || y - 1900 > INT_MAX)
        return false;
    *out = (struct tm){
        .tm_year = (int)(y - 1900),
        .tm_mon = (int)(m - 1),
        .tm_mday = (int)d,
        .tm_hour = (int)(rem / 3600),
        .tm_min = (int)(rem / 60 % 60),
        .tm_sec = (int)(rem % 60),
        .tm_wday = (int)floor_mod(days + 4, 7),
        .tm_yday = (int)(days - days_from_civil(y, 1, 1)),
        .tm_isdst = 0,
    };
    return true;
}

static int ascii_lower(unsigned char c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

int bs_strncasecmp(const char *a, const char *b, size_t n)
{
    const unsigned char *pa = (const unsigned char *)a, *pb = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++) {
        int ca = ascii_lower(pa[i]), cb = ascii_lower(pb[i]);
        if (ca != cb || !ca)
            return ca - cb;
    }
    return 0;
}

int bs_strcasecmp(const char *a, const char *b)
{
    return bs_strncasecmp(a, b, SIZE_MAX);
}

char *bs_strcasestr(const char *haystack, const char *needle)
{
    size_t n = strlen(needle);
    for (const char *h = haystack; *h; h++)
        if (bs_strncasecmp(h, needle, n) == 0)
            return (char *)h;
    return n ? NULL : (char *)haystack;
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

char *bs_url_display(const char *url)
{
    const char *scheme_end = strstr(url, "://");
    const char *auth = scheme_end ? scheme_end + 3 : url;
    const char *auth_end = auth + strcspn(auth, "/?#");
    const char *at = NULL;
    for (const char *q = auth; q < auth_end; q++)
        if (*q == '@')
            at = q;
    if (!at)
        return bs_xstrdup(url);
    return bs_xasprintf("%.*s%s", (int)(auth - url), url, at + 1);
}
