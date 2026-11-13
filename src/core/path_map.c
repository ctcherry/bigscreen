#include "core/path_map.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <utf8proc.h>

#include "core/util.h"

/*
 * A path split into its root and components after normalisation:
 *   "/data/tv"          root "/",  components data, tv
 *   "\\nas\Movies\x"    root "//", components nas, Movies, x
 *   "D:\Media"          root "D:", components Media
 * Empty components (doubled or trailing slashes) are dropped. Matching uses
 * each component in NFC (`norm`); the output is built from the components'
 * original bytes (`parts`), so a name stored decomposed still opens.
 */
typedef struct split_path {
    char *buf;     /* owns the component strings */
    char root[3];
    char **parts;
    char **norm; /* parts[i] in NFC, for matching only; NULL when parts[i] is all ASCII (already NFC) */
    size_t count;
} split_path;

static bool is_ascii(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s >= 0x80)
            return false;
    return true;
}

/* NULL for an all-ASCII component: it is its own NFC form, so no call is made. */
static char *nfc(const char *s)
{
    if (is_ascii(s))
        return NULL;
    char *out = (char *)utf8proc_NFC((const utf8proc_uint8_t *)s);
    return out ? out : bs_xstrdup(s); /* invalid UTF-8: match the bytes as given */
}

static void split(const char *path, split_path *out)
{
    *out = (split_path){0};
    out->buf = bs_xstrdup(path);
    for (char *q = out->buf; *q; q++)
        if (*q == '\\')
            *q = '/';
    char *p = out->buf;
    if (p[0] == '/' && p[1] == '/') {
        strcpy(out->root, "//");
        p += 2;
    } else if (p[0] == '/') {
        strcpy(out->root, "/");
        p += 1;
    } else if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':' &&
               (p[2] == '/' || p[2] == '\0')) {
        out->root[0] = (char)(p[0] & ~0x20); /* drive letters compare upper-case */
        out->root[1] = ':';
        p += 2;
    }
    size_t cap = 0;
    while (*p) {
        while (*p == '/')
            p++;
        if (!*p)
            break;
        char *start = p;
        while (*p && *p != '/')
            p++;
        if (*p)
            *p++ = '\0';
        if (out->count == cap) {
            cap = cap ? cap * 2 : 8;
            out->parts = bs_xrealloc(out->parts, cap * sizeof *out->parts);
            out->norm = bs_xrealloc(out->norm, cap * sizeof *out->norm);
        }
        out->norm[out->count] = nfc(start);
        out->parts[out->count++] = start;
    }
}

static void split_free(split_path *s)
{
    for (size_t i = 0; i < s->count; i++)
        free(s->norm[i]);
    free(s->norm);
    free(s->buf);
    free(s->parts);
}

static bool windows_style(const split_path *s) { return strcmp(s->root, "//") == 0 || s->root[1] == ':'; }

static char *casefold(const char *s)
{
    utf8proc_uint8_t *out = NULL;
    if (utf8proc_map((const utf8proc_uint8_t *)s, 0, &out,
                     UTF8PROC_NULLTERM | UTF8PROC_STABLE | UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD) < 0)
        return bs_xstrdup(s);
    return (char *)out;
}

static bool same_part(const char *a, const char *b, bool fold)
{
    if (!fold)
        return strcmp(a, b) == 0;
    if (is_ascii(a) && is_ascii(b)) { /* case folding of ASCII is A-Z to a-z */
        for (; *a && *b; a++, b++) {
            unsigned char x = (unsigned char)*a, y = (unsigned char)*b;
            if (x >= 'A' && x <= 'Z')
                x += 'a' - 'A';
            if (y >= 'A' && y <= 'Z')
                y += 'a' - 'A';
            if (x != y)
                return false;
        }
        return *a == *b;
    }
    char *fa = casefold(a), *fb = casefold(b);
    bool same = strcmp(fa, fb) == 0;
    free(fa);
    free(fb);
    return same;
}

/* True when `path` is `from` or below it. */
static bool is_below(const split_path *from, const split_path *path)
{
    if (strcmp(from->root, path->root) != 0 || from->count > path->count)
        return false;
    bool fold = windows_style(from);
    for (size_t i = 0; i < from->count; i++)
        if (!same_part(from->norm[i] ? from->norm[i] : from->parts[i],
                       path->norm[i] ? path->norm[i] : path->parts[i], fold))
            return false;
    return true;
}

static char *join_rest(const split_path *path, size_t from)
{
    size_t len = 1;
    for (size_t i = from; i < path->count; i++)
        len += strlen(path->parts[i]) + 1;
    char *out = bs_xmalloc(len);
    char *w = out;
    for (size_t i = from; i < path->count; i++) {
        if (w != out)
            *w++ = '/';
        size_t n = strlen(path->parts[i]);
        memcpy(w, path->parts[i], n);
        w += n;
    }
    *w = '\0';
    return out;
}

char *bs_path_below(const char *from, const char *path)
{
    split_path f, p;
    split(from, &f);
    split(path, &p);
    char *rest = is_below(&f, &p) ? join_rest(&p, f.count) : NULL;
    split_free(&f);
    split_free(&p);
    return rest;
}

bool bs_path_same_folder(const char *a, const char *b)
{
    split_path x, y;
    split(a, &x);
    split(b, &y);
    bool same = x.count == y.count && is_below(&x, &y);
    split_free(&x);
    split_free(&y);
    return same;
}

char *bs_path_map(const bs_path_rule *rules, size_t count, bs_source_scope source, const char *path,
                  size_t *rule_index)
{
    split_path p;
    split(path, &p);
    long best = -1;
    size_t best_depth = 0, best_index = 0;
    for (size_t i = 0; i < count; i++) {
        const bs_path_rule *r = &rules[i];
        if (r->source != BS_SOURCE_BOTH && r->source != source)
            continue;
        split_path f;
        split(r->from, &f);
        if (is_below(&f, &p)) {
            /* Longest `from` wins; for the same `from`, a source-specific
             * rule beats one for both; otherwise the first rule. */
            long score = (long)f.count * 2 + (r->source != BS_SOURCE_BOTH);
            if (score > best) {
                best = score;
                best_depth = f.count;
                best_index = i;
            }
        }
        split_free(&f);
    }
    char *out = NULL;
    if (best >= 0) {
        const char *to = rules[best_index].to;
        size_t n = strlen(to);
        while (n > 1 && to[n - 1] == '/')
            n--;
        char *rest = join_rest(&p, best_depth);
        if (!*rest && n == 2 && to[1] == ':')
            out = bs_xasprintf("%.*s/", (int)n, to); /* "C:" alone means the current folder on C: */
        else if (!*rest)
            out = bs_xstrndup(to, n);
        else if (n == 1 && to[0] == '/')
            out = bs_xasprintf("/%s", rest);
        else
            out = bs_xasprintf("%.*s/%s", (int)n, to, rest);
        free(rest);
        if (rule_index)
            *rule_index = best_index;
    }
    split_free(&p);
    return out;
}
