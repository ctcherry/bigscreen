/* Library Rules for files and Unplayable marks (ticket 21); see library.h. */
#include <stdlib.h>
#include <string.h>

#include "core/failure.h"
#include "core/library.h"
#include "core/log.h"
#include "core/store/catalog.h"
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
              " JOIN episode_file f ON f.sonarr_id = e.episode_file_id AND f.series_key = e.series_key"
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
    /* The last read failed: the cache is empty, and read again after a
     * write of any kind on the connection (`changes` moved), as before
     * ticket 105, but not per lookup (Codex R2D5). */
    bool failed;
    sqlite3_int64 changes; /* sqlite3_total_changes64 when that read failed */
    int64_t writes;   /* bs_catalog_unplayable_writes when read */
    mark *items;      /* by kind, then key */
    size_t count;
    size_t refreshes; /* times the marks were read (bs_library_unplayable_refreshes) */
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

/* The connection's cache, made on first use. */
static mark_cache *cache_of(sqlite3 *db)
{
    mark_cache *c = sqlite3_get_clientdata(db, CACHE_NAME);
    if (!c) {
        c = bs_xcalloc(1, sizeof *c);
        if (sqlite3_set_clientdata(db, CACHE_NAME, c, cache_free) != SQLITE_OK)
            return NULL; /* SQLite has freed it */
    }
    return c;
}

static int mark_cmp(const void *pa, const void *pb)
{
    const mark *a = pa, *b = pb;
    if (a->kind != b->kind)
        return a->kind < b->kind ? -1 : 1;
    return strcmp(a->key, b->key);
}

/* A mark counts only while the catalog's file is the one that failed: the
 * same Movie or Episode, source path, size and dateAdded (a sync prunes
 * the others, catalog.h). CROSS JOIN pins the join order so the marks are
 * the outer loop: each reaches its row through primary keys, and an
 * Episode's mark spreads to every Episode of the Series on the same file
 * (a multi-episode file) through the episode_list index. */
static const char marks_sql[] =
    "SELECT ?1, m.key, u.reason, u.detail"
    "  FROM unplayable u CROSS JOIN movie m"
    " WHERE u.kind = 'movie' AND m.key = u.key AND m.has_file = 1"
    "   AND m.file_path = u.source_path"
    "   AND coalesce(m.file_size, -1) = u.size"
    "   AND coalesce(m.file_date_added_ms, -1) = u.date_added_ms"
    " UNION ALL"
    " SELECT ?2, e.key, u.reason, u.detail"
    "  FROM unplayable u CROSS JOIN episode p CROSS JOIN episode_file f CROSS JOIN episode e"
    " WHERE u.kind = 'episode' AND p.key = u.key"
    "   AND f.sonarr_id = p.episode_file_id AND f.series_key = p.series_key AND f.path = u.source_path"
    "   AND coalesce(f.size, -1) = u.size"
    "   AND coalesce(f.date_added_ms, -1) = u.date_added_ms"
    "   AND e.series_key = p.series_key AND e.episode_file_id = p.episode_file_id";

static mark_cache *fresh_cache(sqlite3 *db)
{
    mark_cache *c = cache_of(db);
    if (!c)
        return NULL;
    int64_t writes = bs_catalog_unplayable_writes(db);
    if (c->valid && c->writes == writes)
        return c;
    if (c->failed && c->writes == writes && c->changes == sqlite3_total_changes64(db))
        return c;
    cache_empty(c);
    c->failed = false;
    c->writes = writes;
    c->refreshes++;
    sqlite3_stmt *st = NULL;
    /* Nearly always none: then the query below isn't worth preparing
     * (cold start, ticket 27). */
    bool any = true;
    if (sqlite3_prepare_v2(db, "SELECT EXISTS (SELECT 1 FROM unplayable)", -1, &st, NULL) == SQLITE_OK) {
        any = sqlite3_step(st) != SQLITE_ROW || sqlite3_column_int(st, 0) != 0;
        sqlite3_finalize(st);
        st = NULL;
    }
    if (!any) {
        c->valid = true;
        return c;
    }
    if (sqlite3_prepare_v2(db, marks_sql, -1, &st, NULL) != SQLITE_OK) {
        BS_LOG_E("library", "Unplayable query failed: %s", sqlite3_errmsg(db));
        c->failed = true;
        c->changes = sqlite3_total_changes64(db);
        return c;
    }
    sqlite3_bind_int(st, 1, BS_SUBJECT_MOVIE);
    sqlite3_bind_int(st, 2, BS_SUBJECT_EPISODE);
    size_t cap = 0;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        if (c->count == cap) {
            cap = cap ? cap * 2 : 16;
            c->items = bs_xrealloc(c->items, cap * sizeof *c->items);
        }
        c->items[c->count++] = (mark){.kind = (bs_subject_kind)sqlite3_column_int(st, 0),
                                      .key = bs_db_column_dup(st, 1),
                                      .reason = bs_failure_from_id((const char *)sqlite3_column_text(st, 2)),
                                      .detail = bs_db_column_dup(st, 3)};
    }
    if (rc != SQLITE_DONE) {
        BS_LOG_E("library", "Unplayable query failed: %s", sqlite3_errmsg(db));
        sqlite3_finalize(st);
        cache_empty(c);
        c->failed = true;
        c->changes = sqlite3_total_changes64(db);
        return c;
    }
    sqlite3_finalize(st);
    c->valid = true;
    if (c->count)
        qsort(c->items, c->count, sizeof *c->items, mark_cmp);
    return c;
}

size_t bs_library_unplayable_refreshes(sqlite3 *db)
{
    const mark_cache *c = sqlite3_get_clientdata(db, CACHE_NAME);
    return c ? c->refreshes : 0;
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
