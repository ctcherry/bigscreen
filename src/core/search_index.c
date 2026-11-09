#include "core/search_index.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <utf8proc.h>
#include <yyjson.h>

#include "core/library.h"
#include "core/log.h"
#include "core/store/db.h"
#include "core/util.h"

/* One name of a Title, in both normal forms. */
typedef struct name {
    char *joined; /* punctuation inside words removed: "spiderman" */
    char *spaced; /* punctuation separates words: "spider man" */
    char **words; /* the words of both forms, each once */
    size_t word_count;
} name;

typedef struct entry {
    bs_search_hit hit; /* strings owned here */
    char *sort;        /* normalised sort title */
    name *names;
    size_t name_count;
} entry;

struct bs_search_index {
    entry *entries;
    size_t count;
};

/* ---- Normalising ------------------------------------------------------------ */

static bool is_alnum_cp(utf8proc_int32_t cp)
{
    if (cp < 0)
        return false;
    switch (utf8proc_category(cp)) {
    case UTF8PROC_CATEGORY_LU:
    case UTF8PROC_CATEGORY_LL:
    case UTF8PROC_CATEGORY_LT:
    case UTF8PROC_CATEGORY_LM:
    case UTF8PROC_CATEGORY_LO:
    case UTF8PROC_CATEGORY_ND:
    case UTF8PROC_CATEGORY_NL:
    case UTF8PROC_CATEGORY_NO:
        return true;
    default:
        return false;
    }
}

static bool is_space_cp(utf8proc_int32_t cp)
{
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r')
        return true;
    utf8proc_category_t c = utf8proc_category(cp);
    return c == UTF8PROC_CATEGORY_ZS || c == UTF8PROC_CATEGORY_ZL || c == UTF8PROC_CATEGORY_ZP;
}

typedef struct buf {
    char *data;
    size_t len, cap;
} buf;

static void buf_put(buf *b, const void *bytes, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->len + n + 1) * 2;
        b->data = bs_xrealloc(b->data, b->cap);
    }
    memcpy(b->data + b->len, bytes, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void buf_cp(buf *b, utf8proc_int32_t cp)
{
    utf8proc_uint8_t utf8[4];
    utf8proc_ssize_t n = utf8proc_encode_char(cp, utf8);
    if (n > 0)
        buf_put(b, utf8, (size_t)n);
}

/* One space, never two in a row and never leading. */
static void buf_sep(buf *b)
{
    if (b->len && b->data[b->len - 1] != ' ')
        buf_put(b, " ", 1);
}

static void buf_finish(buf *b)
{
    while (b->len && b->data[b->len - 1] == ' ')
        b->data[--b->len] = '\0';
    if (!b->data)
        buf_put(b, "", 0);
}

/* Both normal forms of `text`. */
static void normalise_forms(const char *text, char **joined, char **spaced)
{
    utf8proc_uint8_t *mapped = NULL;
    utf8proc_ssize_t len = utf8proc_map((const utf8proc_uint8_t *)text, 0, &mapped,
                                        UTF8PROC_NULLTERM | UTF8PROC_DECOMPOSE | UTF8PROC_CASEFOLD |
                                            UTF8PROC_STRIPMARK | UTF8PROC_COMPAT | UTF8PROC_LUMP |
                                            UTF8PROC_IGNORE);
    buf j = {0}, s = {0};
    if (len >= 0) {
        utf8proc_int32_t *cps = bs_xmalloc(((size_t)len + 1) * sizeof *cps);
        size_t n = 0;
        for (utf8proc_ssize_t at = 0; at < len;) {
            utf8proc_int32_t cp;
            utf8proc_ssize_t used = utf8proc_iterate(mapped + at, len - at, &cp);
            if (used <= 0)
                break;
            cps[n++] = cp;
            at += used;
        }
        for (size_t i = 0; i < n; i++) {
            utf8proc_int32_t cp = cps[i];
            if (cp == '&') {
                buf_sep(&j);
                buf_sep(&s);
                buf_put(&j, "and", 3);
                buf_put(&s, "and", 3);
                buf_sep(&j);
                buf_sep(&s);
            } else if (is_alnum_cp(cp)) {
                buf_cp(&j, cp);
                buf_cp(&s, cp);
            } else {
                bool inside = !is_space_cp(cp) && i > 0 && is_alnum_cp(cps[i - 1]) && i + 1 < n &&
                              is_alnum_cp(cps[i + 1]);
                if (!inside)
                    buf_sep(&j);
                buf_sep(&s);
            }
        }
        free(cps);
    }
    free(mapped);
    buf_finish(&j);
    buf_finish(&s);
    *joined = j.data;
    *spaced = s.data;
}

char *bs_search_normalise(const char *text)
{
    char *joined, *spaced;
    normalise_forms(text, &joined, &spaced);
    free(spaced);
    return joined;
}

/* Pushes copies of the space-separated words of a normalised string. */
static void split_words(const char *norm, bs_ptr_list *out)
{
    const char *p = norm;
    while (*p) {
        while (*p == ' ')
            p++;
        const char *end = p;
        while (*end && *end != ' ')
            end++;
        if (end > p)
            bs_ptr_list_push(out, bs_xstrndup(p, (size_t)(end - p)));
        p = end;
    }
}

/* ---- Building -------------------------------------------------------------------- */

static void name_make(name *n, const char *text)
{
    normalise_forms(text, &n->joined, &n->spaced);
    bs_ptr_list all = {0};
    split_words(n->joined, &all);
    split_words(n->spaced, &all);
    for (size_t i = 0; i < all.count; i++) {
        bool seen = false;
        for (size_t k = 0; k < n->word_count && !seen; k++)
            seen = strcmp(n->words[k], all.items[i]) == 0;
        if (seen) {
            free(all.items[i]);
        } else {
            n->words = bs_xrealloc(n->words, (n->word_count + 1) * sizeof *n->words);
            n->words[n->word_count++] = all.items[i];
        }
    }
    free(all.items);
}

static void name_free(name *n)
{
    free(n->joined);
    free(n->spaced);
    for (size_t i = 0; i < n->word_count; i++)
        free(n->words[i]);
    free(n->words);
}

static void entry_add_name(entry *e, const char *text)
{
    if (!text || !*text)
        return;
    name probe = {0};
    name_make(&probe, text);
    bool keep = *probe.joined != '\0';
    for (size_t i = 0; keep && i < e->name_count; i++)
        keep = strcmp(e->names[i].joined, probe.joined) != 0 || strcmp(e->names[i].spaced, probe.spaced) != 0;
    if (!keep) {
        name_free(&probe);
        return;
    }
    e->names = bs_xrealloc(e->names, (e->name_count + 1) * sizeof *e->names);
    e->names[e->name_count++] = probe;
}

/* The sort title, the alternate titles (a JSON array of strings) and, for a
 * Movie, the original title of one catalog row. */
static void add_catalog_names(sqlite3 *db, const char *table, bool has_original, entry *e)
{
    char *sql = bs_xasprintf("SELECT sort_title, alternate_titles%s FROM %s WHERE key = ?1",
                             has_original ? ", original_title" : "", table);
    sqlite3_stmt *st;
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
    free(sql);
    if (rc != SQLITE_OK) {
        BS_LOG_E("search", "title query failed: %s", sqlite3_errmsg(db));
        return;
    }
    bs_db_bind_text(st, 1, e->hit.key);
    if (sqlite3_step(st) == SQLITE_ROW) {
        char *sort = bs_db_column_dup(st, 0);
        e->sort = bs_search_normalise(sort && *sort ? sort : e->hit.title);
        free(sort);
        char *alts = bs_db_column_dup(st, 1);
        yyjson_doc *doc = alts ? yyjson_read(alts, strlen(alts), 0) : NULL;
        size_t i, n;
        yyjson_val *el;
        yyjson_arr_foreach(yyjson_doc_get_root(doc), i, n, el)
        {
            if (yyjson_is_str(el))
                entry_add_name(e, yyjson_get_str(el));
        }
        yyjson_doc_free(doc);
        free(alts);
        if (has_original) {
            char *original = bs_db_column_dup(st, 2);
            entry_add_name(e, original);
            free(original);
        }
    }
    sqlite3_finalize(st);
}

static char *dup_or_null(const char *s) { return s ? bs_xstrdup(s) : NULL; }

static entry *new_entry(bs_search_index *index, bool is_series, const char *key, const char *title, int year,
                        const char *poster, const char *fanart, const char *clearlogo)
{
    index->entries = bs_xrealloc(index->entries, (index->count + 1) * sizeof *index->entries);
    entry *e = &index->entries[index->count++];
    *e = (entry){.hit = {.is_series = is_series,
                         .key = bs_xstrdup(key),
                         .title = bs_xstrdup(title),
                         .year = year,
                         .poster = dup_or_null(poster),
                         .fanart = dup_or_null(fanart),
                         .clearlogo = dup_or_null(clearlogo)}};
    entry_add_name(e, title);
    return e;
}

bs_search_index *bs_search_index_build(sqlite3 *db)
{
    bs_search_index *index = bs_xcalloc(1, sizeof *index);
    bs_library_movies movies;
    if (bs_library_movies_az(db, &movies)) {
        for (size_t i = 0; i < movies.count; i++) {
            const bs_library_movie *m = &movies.items[i];
            entry *e = new_entry(index, false, m->key, m->title, m->year, m->poster, m->fanart, m->clearlogo);
            add_catalog_names(db, "movie", true, e);
            if (!e->sort)
                e->sort = bs_search_normalise(m->title);
        }
    }
    bs_library_movies_clear(&movies);
    bs_library_series_list series;
    if (bs_library_series_az(db, &series)) {
        for (size_t i = 0; i < series.count; i++) {
            const bs_library_series *s = &series.items[i];
            entry *e = new_entry(index, true, s->key, s->title, s->year, s->poster, s->fanart, s->clearlogo);
            add_catalog_names(db, "series", false, e);
            if (!e->sort)
                e->sort = bs_search_normalise(s->title);
        }
    }
    bs_library_series_list_clear(&series);
    return index;
}

void bs_search_index_free(bs_search_index *index)
{
    if (!index)
        return;
    for (size_t i = 0; i < index->count; i++) {
        entry *e = &index->entries[i];
        free((char *)e->hit.key);
        free((char *)e->hit.title);
        free((char *)e->hit.poster);
        free((char *)e->hit.fanart);
        free((char *)e->hit.clearlogo);
        free(e->sort);
        for (size_t n = 0; n < e->name_count; n++)
            name_free(&e->names[n]);
        free(e->names);
    }
    free(index->entries);
    free(index);
}

size_t bs_search_index_title_count(const bs_search_index *index) { return index->count; }

/* ---- Querying ------------------------------------------------------------------- */

typedef struct ranked {
    const entry *e;
    int rank; /* 0 = the main title starts with the query, 1 = any other match */
} ranked;

static bool name_matches(const name *n, char *const *qwords, size_t qcount)
{
    for (size_t q = 0; q < qcount; q++) {
        size_t len = strlen(qwords[q]);
        bool found = false;
        for (size_t w = 0; w < n->word_count && !found; w++)
            found = strncmp(n->words[w], qwords[q], len) == 0;
        if (!found)
            return false;
    }
    return true;
}

static int compare_ranked(const void *a, const void *b)
{
    const ranked *x = a, *y = b;
    if (x->rank != y->rank)
        return x->rank - y->rank;
    int c = strcmp(x->e->sort, y->e->sort);
    if (c)
        return c;
    return strcmp(x->e->hit.key, y->e->hit.key);
}

void bs_search_index_query(const bs_search_index *index, const char *query, bs_search_hits *out)
{
    *out = (bs_search_hits){0};
    char *phrase = bs_search_normalise(query ? query : "");
    bs_ptr_list qwords = {0};
    split_words(phrase, &qwords);
    if (qwords.count) {
        size_t plen = strlen(phrase);
        ranked *found = bs_xmalloc((index->count + 1) * sizeof *found);
        size_t n = 0;
        for (size_t i = 0; i < index->count; i++) {
            const entry *e = &index->entries[i];
            int best = -1;
            for (size_t k = 0; k < e->name_count; k++) {
                const name *nm = &e->names[k];
                if (!name_matches(nm, (char *const *)qwords.items, qwords.count))
                    continue;
                /* Tier 0 is the main title starting with the query (names[0]);
                 * an alternate or original title that starts with it ranks
                 * with the word matches, so "star" lists Star Wars before a
                 * Title merely also known as "Star Wars: Andor". */
                bool starts = strncmp(nm->joined, phrase, plen) == 0 || strncmp(nm->spaced, phrase, plen) == 0;
                int rank = k == 0 && starts ? 0 : 1;
                if (best < 0 || rank < best)
                    best = rank;
            }
            if (best >= 0)
                found[n++] = (ranked){e, best};
        }
        qsort(found, n, sizeof *found, compare_ranked);
        out->items = bs_xmalloc((n + 1) * sizeof *out->items);
        for (size_t i = 0; i < n; i++)
            out->items[i] = found[i].e->hit;
        out->count = n;
        free(found);
    }
    bs_ptr_list_clear(&qwords, free);
    free(phrase);
}

void bs_search_hits_clear(bs_search_hits *hits)
{
    free(hits->items);
    *hits = (bs_search_hits){0};
}
