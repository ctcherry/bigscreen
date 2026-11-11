/* Library Rules for files and Unplayable marks (ticket 21); see library.h. */
#include <stdlib.h>
#include <string.h>

#include "core/failure.h"
#include "core/library.h"
#include "core/log.h"
#include "core/path_map.h"
#include "core/store/db.h"
#include "core/util.h"

/* ---- The file a Movie or Episode plays ------------------------------------------- */

void bs_library_file_clear(bs_library_file *f)
{
    free(f->source_path);
    free(f->title);
    *f = (bs_library_file){.size = -1, .date_added_ms = -1};
}

bool bs_library_file_of(sqlite3 *db, bs_subject_kind kind, const char *key, bs_library_file *out)
{
    *out = (bs_library_file){.size = -1, .date_added_ms = -1};
    const char *sql = NULL;
    if (kind == BS_SUBJECT_MOVIE) {
        out->source = BS_SOURCE_RADARR;
        sql = "SELECT file_path, file_size, file_date_added_ms, title FROM movie"
              " WHERE key = ?1 AND has_file = 1 AND file_path IS NOT NULL";
    } else if (kind == BS_SUBJECT_EPISODE) {
        out->source = BS_SOURCE_SONARR;
        sql = "SELECT f.path, f.size, f.date_added_ms, s.title FROM episode e"
              " JOIN episode_file f ON f.sonarr_id = e.episode_file_id"
              " JOIN series s ON s.key = e.series_key"
              " WHERE e.key = ?1 AND f.path IS NOT NULL";
    } else {
        return false;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "file query failed: %s", sqlite3_errmsg(db));
        return false;
    }
    bs_db_bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW) {
        out->source_path = bs_db_column_dup(st, 0);
        if (sqlite3_column_type(st, 1) != SQLITE_NULL)
            out->size = sqlite3_column_int64(st, 1);
        if (sqlite3_column_type(st, 2) != SQLITE_NULL)
            out->date_added_ms = sqlite3_column_int64(st, 2);
        out->title = bs_db_column_dup(st, 3);
    }
    sqlite3_finalize(st);
    if (!out->source_path) {
        bs_library_file_clear(out);
        return false;
    }
    return true;
}

/* ---- bs_mapped_path(path, source) ---------------------------------------------- */

typedef struct path_rules {
    bs_path_rule *rules;
    size_t count;
} path_rules;

static void path_rules_free(void *data)
{
    path_rules *r = data;
    for (size_t i = 0; i < r->count; i++) {
        free(r->rules[i].from);
        free(r->rules[i].to);
    }
    free(r->rules);
    free(r);
}

static void mapped_path_fn(sqlite3_context *ctx, int argc, sqlite3_value **argv)
{
    (void)argc;
    const path_rules *r = sqlite3_user_data(ctx);
    const char *path = (const char *)sqlite3_value_text(argv[0]);
    const char *source = (const char *)sqlite3_value_text(argv[1]);
    if (!path || !source) {
        sqlite3_result_null(ctx);
        return;
    }
    bs_source_scope scope = strcmp(source, "sonarr") == 0 ? BS_SOURCE_SONARR : BS_SOURCE_RADARR;
    char *mapped = bs_path_map(r->rules, r->count, scope, path, NULL);
    if (mapped)
        sqlite3_result_text(ctx, mapped, -1, free);
    else
        sqlite3_result_null(ctx);
}

/* ---- The marks, cached per connection ------------------------------------------- */

#define CACHE_NAME "bs_unplayable"

typedef struct mark {
    bs_subject_kind kind;
    char *key;
    bs_failure reason;
    char *detail;
} mark;

typedef struct mark_cache {
    bool valid;
    sqlite3_int64 changes; /* sqlite3_total_changes64 when read */
    mark *items;           /* by kind, then key */
    size_t count;
} mark_cache;

static void cache_empty(mark_cache *c)
{
    for (size_t i = 0; i < c->count; i++) {
        free(c->items[i].key);
        free(c->items[i].detail);
    }
    free(c->items);
    c->items = NULL;
    c->count = 0;
    c->valid = false;
}

static void cache_free(void *data)
{
    cache_empty(data);
    free(data);
}

void bs_library_use_path_map(sqlite3 *db, const bs_path_rule *rules, size_t count)
{
    path_rules *r = bs_xcalloc(1, sizeof *r);
    r->rules = bs_xcalloc(count + 1, sizeof *r->rules);
    r->count = count;
    for (size_t i = 0; i < count; i++)
        r->rules[i] = (bs_path_rule){.from = bs_xstrdup(rules[i].from),
                                     .to = bs_xstrdup(rules[i].to),
                                     .source = rules[i].source,
                                     .line = rules[i].line};
    if (sqlite3_create_function_v2(db, "bs_mapped_path", 2, SQLITE_UTF8 | SQLITE_DETERMINISTIC, r, mapped_path_fn,
                                   NULL, NULL, path_rules_free) != SQLITE_OK)
        BS_LOG_E("library", "can't add bs_mapped_path: %s", sqlite3_errmsg(db));
    sqlite3_set_clientdata(db, CACHE_NAME, bs_xcalloc(1, sizeof(mark_cache)), cache_free);
}

static int mark_cmp(const void *pa, const void *pb)
{
    const mark *a = pa, *b = pb;
    if (a->kind != b->kind)
        return a->kind < b->kind ? -1 : 1;
    return strcmp(a->key, b->key);
}

/* A mark counts only while the catalog's file is the one that failed: the
 * same Media Share path, size and dateAdded. */
static const char marks_sql[] =
    "SELECT ?1, m.key, u.reason, u.detail FROM unplayable u"
    " JOIN movie m ON m.has_file = 1 AND m.file_path IS NOT NULL"
    "  AND COALESCE(m.file_size, -1) = u.size AND COALESCE(m.file_date_added_ms, -1) = u.date_added_ms"
    " WHERE bs_mapped_path(m.file_path, 'radarr') = u.path"
    " UNION ALL"
    " SELECT ?2, e.key, u.reason, u.detail FROM unplayable u"
    " JOIN episode_file f ON f.path IS NOT NULL"
    "  AND COALESCE(f.size, -1) = u.size AND COALESCE(f.date_added_ms, -1) = u.date_added_ms"
    " JOIN episode e ON e.episode_file_id = f.sonarr_id"
    " WHERE bs_mapped_path(f.path, 'sonarr') = u.path";

static mark_cache *fresh_cache(sqlite3 *db)
{
    mark_cache *c = sqlite3_get_clientdata(db, CACHE_NAME);
    if (!c)
        return NULL; /* no path map: nothing is Unplayable */
    sqlite3_int64 changes = sqlite3_total_changes64(db);
    if (c->valid && c->changes == changes)
        return c;
    cache_empty(c);
    c->valid = true;
    c->changes = changes;
    sqlite3_stmt *st = NULL;
    /* Nearly always none: then the join below, which maps every file's
     * path, isn't worth running (cold start, ticket 27). */
    bool any = true;
    if (sqlite3_prepare_v2(db, "SELECT EXISTS (SELECT 1 FROM unplayable)", -1, &st, NULL) == SQLITE_OK) {
        any = sqlite3_step(st) != SQLITE_ROW || sqlite3_column_int(st, 0) != 0;
        sqlite3_finalize(st);
        st = NULL;
    }
    if (!any)
        return c;
    if (sqlite3_prepare_v2(db, marks_sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Unplayable query failed: %s", sqlite3_errmsg(db));
        return c;
    }
    sqlite3_bind_int(st, 1, BS_SUBJECT_MOVIE);
    sqlite3_bind_int(st, 2, BS_SUBJECT_EPISODE);
    size_t cap = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        if (c->count == cap) {
            cap = cap ? cap * 2 : 16;
            c->items = bs_xrealloc(c->items, cap * sizeof *c->items);
        }
        c->items[c->count++] = (mark){.kind = (bs_subject_kind)sqlite3_column_int(st, 0),
                                      .key = bs_db_column_dup(st, 1),
                                      .reason = bs_failure_from_id((const char *)sqlite3_column_text(st, 2)),
                                      .detail = bs_db_column_dup(st, 3)};
    }
    sqlite3_finalize(st);
    if (c->count)
        qsort(c->items, c->count, sizeof *c->items, mark_cmp);
    return c;
}

bool bs_library_unplayable(sqlite3 *db, bs_subject_kind kind, const char *key, char **reason)
{
    if (reason)
        *reason = NULL;
    mark_cache *c = key ? fresh_cache(db) : NULL;
    if (!c || !c->count)
        return false;
    mark probe = {.kind = kind, .key = (char *)key};
    const mark *m = bsearch(&probe, c->items, c->count, sizeof *c->items, mark_cmp);
    if (!m)
        return false;
    if (reason)
        *reason = bs_failure_sentence(m->reason, m->detail, kind == BS_SUBJECT_EPISODE ? "Sonarr" : "Radarr");
    return true;
}
