/*
 * The art store's SQLite backend (ticket 37b, option A): art.v1.db in the
 * cache folder, not the catalog.
 *
 *   art(id INTEGER PRIMARY KEY, key TEXT, variant INT, w INT, h INT, data BLOB, UNIQUE(key, variant))
 *
 * A rowid table (sqlite3_blob_open needs a rowid, and large rows don't
 * suit WITHOUT ROWID), 64 KiB pages (a 125 KB image is two or three pages,
 * not about 31 overflow pages), incremental auto-vacuum, WAL with
 * synchronous=NORMAL, and no memory map (positional reads only; see the
 * trial design).
 *
 * One writer connection, shared by the pipeline's workers and the store's
 * import thread under a mutex; each loader its own read-only connection,
 * which finds the row's id in the (key, variant) index and reads it with
 * sqlite3_blob_read into a buffer of exactly its size, in one read
 * transaction. Under WAL a reader never waits for
 * the writer.
 *
 * Every call holds `life` shared; quarantine (after SQLITE_CORRUPT or
 * SQLITE_NOTADB) takes it exclusively, closes every connection and renames
 * the database to art.v1.db.bad.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <sqlite3.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/art_io.h"
#include "platform/art_store_backend.h"
#include "platform/platform.h"

#define DB_NAME "art.v1.db"
#define VACUUM_FREE_BYTES (32ll << 20) /* incremental vacuum once the free pages pass this */
#define JOURNAL_LIMIT "67108864"       /* the -wal file is truncated back to 64 MB after a checkpoint */

typedef struct sq_reader {
    sqlite3 *db;
    sqlite3_stmt *find;
    struct sq_reader *next;
} sq_reader;

typedef struct sq {
    bs_art_backend base;
    char *path;
    pthread_rwlock_t life;
    bool closed; /* quarantined: every connection is gone (under life, exclusively) */
    pthread_mutex_t wlock; /* the writer and its statements */
    sqlite3 *w;
    sqlite3_stmt *w_find, *w_have, *w_put, *w_import, *w_remove;
    pthread_mutex_t rlock; /* the list of readers */
    sq_reader *readers;
} sq;

static bool is_broken(int rc)
{
    rc &= 0xff;
    return rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB;
}

static bs_art_rc rc_of(int rc) { return is_broken(rc) ? BS_ART_BROKEN : BS_ART_FAIL; }

static char *shown(const char *path) { return bs_path_display(bs_host_fs()->path_style, path); }

/* Moves a broken database aside (nothing has it open). */
static void set_aside(const char *path)
{
    char *bad = bs_xasprintf("%s.bad", path);
    int err = bs_osfile_rename(path, bad);
    char *s = shown(bad);
    if (err)
        BS_LOG_W("art", "couldn't move the broken art store to %s: %s", s, strerror(err));
    else
        BS_LOG_W("art", "the broken art store is now %s; the next launch imports the art again", s);
    free(s);
    free(bad);
    for (int i = 0; i < 2; i++) {
        char *side = bs_xasprintf("%s%s", path, i ? "-shm" : "-wal");
        bs_osfile_remove(side);
        free(side);
    }
}

static int exec(sqlite3 *db, const char *sql) { return sqlite3_exec(db, sql, NULL, NULL, NULL); }

static int prepare(sqlite3 *db, const char *sql, sqlite3_stmt **st)
{
    return sqlite3_prepare_v3(db, sql, -1, SQLITE_PREPARE_PERSISTENT, st, NULL);
}

static void finalize_writer(sq *s)
{
    sqlite3_finalize(s->w_find);
    sqlite3_finalize(s->w_have);
    sqlite3_finalize(s->w_put);
    sqlite3_finalize(s->w_import);
    sqlite3_finalize(s->w_remove);
    s->w_find = s->w_have = s->w_put = s->w_import = s->w_remove = NULL;
    sqlite3_close_v2(s->w);
    s->w = NULL;
}

static bs_art_backend *sq_open(const char *dir, bool *broken, double *open_ms, double *index_ms)
{
    *broken = false;
    *open_ms = *index_ms = -1;
    sq *s = bs_xcalloc(1, sizeof *s);
    s->base.ops = &bs_art_sqlite_ops;
    s->path = bs_path_join(bs_host_fs()->path_style, dir, DB_NAME);
    pthread_rwlock_init(&s->life, NULL);
    pthread_mutex_init(&s->wlock, NULL);
    pthread_mutex_init(&s->rlock, NULL);
    /* The open, and the first read of the file (journal_mode reads its
     * header): where Defender would scan it. */
    uint64_t t0 = bs_art_io_now();
    int rc = sqlite3_open_v2(s->path, &s->w, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, NULL);
    const char *step = "open";
    if (rc == SQLITE_OK) {
        sqlite3_busy_timeout(s->w, 5000);
        /* page_size and auto_vacuum only take on a new, empty database. */
        rc = exec(s->w, "PRAGMA page_size = 65536; PRAGMA auto_vacuum = INCREMENTAL; PRAGMA journal_mode = WAL;");
        step = "set up";
    }
    uint64_t t1 = bs_art_io_now();
    if (rc == SQLITE_OK) {
        rc = exec(s->w, "PRAGMA synchronous = NORMAL; PRAGMA mmap_size = 0; PRAGMA journal_size_limit = " JOURNAL_LIMIT
                        "; CREATE TABLE IF NOT EXISTS art(id INTEGER PRIMARY KEY, key TEXT NOT NULL, variant INT NOT "
                        "NULL, w INT, h INT, data BLOB NOT NULL, UNIQUE(key, variant)); CREATE TABLE IF NOT EXISTS "
                        "meta(k TEXT PRIMARY KEY, v TEXT);");
        step = "create the tables";
    }
    if (rc == SQLITE_OK) {
        step = "prepare";
        static const char *const sql[5] = {
            "SELECT id FROM art WHERE key = ?1 AND variant = ?2", /* both from the index */
            "SELECT variant FROM art WHERE key = ?1",
            "INSERT OR REPLACE INTO art(key, variant, w, h, data) VALUES (?1, ?2, ?3, ?4, ?5)",
            "INSERT OR IGNORE INTO art(key, variant, w, h, data) VALUES (?1, ?2, ?3, ?4, ?5)",
            "DELETE FROM art WHERE key = ?1 AND variant = ?2",
        };
        sqlite3_stmt **out[5] = {&s->w_find, &s->w_have, &s->w_put, &s->w_import, &s->w_remove};
        for (int i = 0; i < 5 && rc == SQLITE_OK; i++)
            rc = prepare(s->w, sql[i], out[i]);
    }
    /* The first lookup: the import marker. */
    if (rc == SQLITE_OK) {
        sqlite3_stmt *st = NULL;
        step = "read";
        rc = sqlite3_prepare_v2(s->w, "SELECT v FROM meta WHERE k = 'imported'", -1, &st, NULL);
        if (rc == SQLITE_OK) {
            rc = sqlite3_step(st);
            rc = rc == SQLITE_ROW || rc == SQLITE_DONE ? SQLITE_OK : rc;
        }
        sqlite3_finalize(st);
    }
    uint64_t t2 = bs_art_io_now();
    if (rc != SQLITE_OK) {
        char *p = shown(s->path);
        BS_LOG_W("art", "art store %s: can't %s: %s; the files serve this run", p, step,
                 s->w ? sqlite3_errmsg(s->w) : sqlite3_errstr(rc));
        free(p);
        *broken = is_broken(rc) || (s->w && is_broken(sqlite3_extended_errcode(s->w)));
        finalize_writer(s);
        if (*broken)
            set_aside(s->path);
        pthread_rwlock_destroy(&s->life);
        pthread_mutex_destroy(&s->wlock);
        pthread_mutex_destroy(&s->rlock);
        free(s->path);
        free(s);
        return NULL;
    }
    *open_ms = (double)(t1 - t0) / 1e6;
    *index_ms = (double)(t2 - t1) / 1e6;
    return &s->base;
}

static void close_readers(sq *s)
{
    pthread_mutex_lock(&s->rlock);
    for (sq_reader *r = s->readers; r; r = r->next) {
        sqlite3_finalize(r->find);
        sqlite3_close_v2(r->db);
        r->find = NULL;
        r->db = NULL;
    }
    pthread_mutex_unlock(&s->rlock);
}

static void sq_close(bs_art_backend *b)
{
    sq *s = (sq *)b;
    close_readers(s);
    pthread_mutex_lock(&s->rlock);
    for (sq_reader *r = s->readers, *next; r; r = next) {
        next = r->next;
        free(r);
    }
    s->readers = NULL;
    pthread_mutex_unlock(&s->rlock);
    finalize_writer(s);
    pthread_rwlock_destroy(&s->life);
    pthread_mutex_destroy(&s->wlock);
    pthread_mutex_destroy(&s->rlock);
    free(s->path);
    free(s);
}

static void *sq_reader_open(bs_art_backend *b)
{
    sq *s = (sq *)b;
    pthread_rwlock_rdlock(&s->life);
    sq_reader *r = NULL;
    if (!s->closed) {
        sqlite3 *db = NULL;
        sqlite3_stmt *find = NULL;
        int rc = sqlite3_open_v2(s->path, &db, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, NULL);
        if (rc == SQLITE_OK) {
            sqlite3_busy_timeout(db, 5000);
            rc = exec(db, "PRAGMA mmap_size = 0");
        }
        if (rc == SQLITE_OK)
            rc = prepare(db, "SELECT id FROM art WHERE key = ?1 AND variant = ?2", &find);
        if (rc == SQLITE_OK) {
            r = bs_xcalloc(1, sizeof *r);
            r->db = db;
            r->find = find;
            pthread_mutex_lock(&s->rlock);
            r->next = s->readers;
            s->readers = r;
            pthread_mutex_unlock(&s->rlock);
        } else {
            BS_LOG_W("art", "art store: can't open a reader (%s); this loader shares the writer",
                     db ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
            sqlite3_finalize(find);
            sqlite3_close_v2(db);
        }
    }
    pthread_rwlock_unlock(&s->life);
    return r;
}

static void sq_reader_close(bs_art_backend *b, void *reader)
{
    sq *s = (sq *)b;
    sq_reader *r = reader;
    if (!r)
        return;
    pthread_rwlock_rdlock(&s->life);
    pthread_mutex_lock(&s->rlock);
    for (sq_reader **p = &s->readers; *p; p = &(*p)->next) {
        if (*p == r) {
            *p = r->next;
            break;
        }
    }
    pthread_mutex_unlock(&s->rlock);
    sqlite3_finalize(r->find);
    sqlite3_close_v2(r->db);
    free(r);
    pthread_rwlock_unlock(&s->life);
}

static void bind_key(sqlite3_stmt *st, const char *key, bs_art_variant v)
{
    sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
    sqlite3_bind_int(st, 2, (int)v);
}

/* Finds the row and reads it, in one read transaction: the lookup (open),
 * the blob read (read), and the blob's and the transaction's release
 * (close). The find statement stays active until the blob is read, so the
 * row can't go between the two, and the WAL read lock is taken and given
 * back once a get (each is a system call; under Wine a wineserver round
 * trip). */
static bs_art_rc read_row(sqlite3 *db, sqlite3_stmt *find, const char *key, bs_art_variant v, unsigned char **data,
                          size_t *len, uint64_t *ns)
{
    uint64_t t0 = bs_art_io_now();
    bind_key(find, key, v);
    int rc = sqlite3_step(find);
    uint64_t t1 = bs_art_io_now();
    if (ns)
        ns[BS_ART_IO_OPEN] += t1 - t0;
    bs_art_rc out = BS_ART_OK;
    unsigned char *buf = NULL;
    int n = 0;
    if (rc == SQLITE_ROW) {
        sqlite3_blob *blob = NULL;
        int brc = sqlite3_blob_open(db, "main", "art", "data", sqlite3_column_int64(find, 0), 0, &blob);
        if (brc == SQLITE_OK) {
            n = sqlite3_blob_bytes(blob);
            buf = bs_xmalloc(n > 0 ? (size_t)n : 1);
            brc = sqlite3_blob_read(blob, buf, n, 0);
        }
        uint64_t t2 = bs_art_io_now();
        if (ns)
            ns[BS_ART_IO_READ] += t2 - t1;
        int closed = sqlite3_blob_close(blob);
        if (brc == SQLITE_OK)
            brc = closed;
        if (brc != SQLITE_OK) {
            free(buf);
            buf = NULL;
            out = rc_of(brc);
        }
        t1 = t2;
    } else {
        out = rc == SQLITE_DONE ? BS_ART_MISS : BS_ART_FAIL;
    }
    int reset = sqlite3_reset(find); /* ends the read transaction */
    sqlite3_clear_bindings(find);
    if (ns)
        ns[BS_ART_IO_CLOSE] += bs_art_io_now() - t1;
    if (out == BS_ART_FAIL && is_broken(reset != SQLITE_OK ? reset : rc))
        out = BS_ART_BROKEN;
    if (out != BS_ART_OK)
        return out;
    *data = buf;
    *len = (size_t)n;
    return BS_ART_OK;
}

static bs_art_rc sq_get(bs_art_backend *b, void *reader, const char *key, bs_art_variant v, unsigned char **data,
                        size_t *len, uint64_t *ns)
{
    sq *s = (sq *)b;
    sq_reader *r = reader;
    *data = NULL;
    *len = 0;
    pthread_rwlock_rdlock(&s->life);
    bs_art_rc rc = BS_ART_BROKEN;
    if (!s->closed) {
        if (r && r->db) {
            rc = read_row(r->db, r->find, key, v, data, len, ns);
        } else {
            pthread_mutex_lock(&s->wlock);
            rc = read_row(s->w, s->w_find, key, v, data, len, ns);
            pthread_mutex_unlock(&s->wlock);
        }
    }
    pthread_rwlock_unlock(&s->life);
    return rc;
}

static bs_art_rc sq_have(bs_art_backend *b, const char *key, bool have[BS_ART_VARIANT_COUNT])
{
    sq *s = (sq *)b;
    for (int i = 0; i < BS_ART_VARIANT_COUNT; i++)
        have[i] = false;
    pthread_rwlock_rdlock(&s->life);
    bs_art_rc out = BS_ART_BROKEN;
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        sqlite3_bind_text(s->w_have, 1, key, -1, SQLITE_STATIC);
        int rc;
        while ((rc = sqlite3_step(s->w_have)) == SQLITE_ROW) {
            int v = sqlite3_column_int(s->w_have, 0);
            if (v >= 0 && v < BS_ART_VARIANT_COUNT)
                have[v] = true;
        }
        int reset = sqlite3_reset(s->w_have);
        sqlite3_clear_bindings(s->w_have);
        pthread_mutex_unlock(&s->wlock);
        out = rc == SQLITE_DONE ? BS_ART_OK : rc_of(reset != SQLITE_OK ? reset : rc);
    }
    pthread_rwlock_unlock(&s->life);
    return out;
}

/* One insert with the writer's lock held. */
static int insert(sqlite3_stmt *st, const char *key, bs_art_variant v, const unsigned char *data, size_t len, int w,
                  int h)
{
    bind_key(st, key, v);
    sqlite3_bind_int(st, 3, w);
    sqlite3_bind_int(st, 4, h);
    sqlite3_bind_blob64(st, 5, data, len, SQLITE_STATIC);
    int rc = sqlite3_step(st);
    int reset = sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    return rc == SQLITE_DONE ? SQLITE_OK : reset != SQLITE_OK ? reset : rc;
}

static bs_art_rc sq_put(bs_art_backend *b, const char *key, bs_art_variant v, const unsigned char *data, size_t len,
                        int w, int h)
{
    sq *s = (sq *)b;
    pthread_rwlock_rdlock(&s->life);
    bs_art_rc out = BS_ART_BROKEN;
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        int rc = insert(s->w_put, key, v, data, len, w, h);
        pthread_mutex_unlock(&s->wlock);
        out = rc == SQLITE_OK ? BS_ART_OK : rc_of(rc);
    }
    pthread_rwlock_unlock(&s->life);
    return out;
}

static bs_art_rc sq_import(bs_art_backend *b, const bs_art_item *items, size_t n, size_t *added)
{
    sq *s = (sq *)b;
    *added = 0;
    pthread_rwlock_rdlock(&s->life);
    bs_art_rc out = BS_ART_BROKEN;
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        int rc = exec(s->w, "BEGIN IMMEDIATE");
        for (size_t i = 0; i < n && rc == SQLITE_OK; i++) {
            rc = insert(s->w_import, items[i].key, items[i].v, items[i].data, items[i].len, items[i].w, items[i].h);
            *added += rc == SQLITE_OK && sqlite3_changes(s->w) > 0;
        }
        if (rc == SQLITE_OK)
            rc = exec(s->w, "COMMIT");
        if (rc != SQLITE_OK) {
            exec(s->w, "ROLLBACK");
            *added = 0;
        }
        pthread_mutex_unlock(&s->wlock);
        out = rc == SQLITE_OK ? BS_ART_OK : rc_of(rc);
    }
    pthread_rwlock_unlock(&s->life);
    return out;
}

static bs_art_rc sq_remove(bs_art_backend *b, const char *key, bs_art_variant v)
{
    sq *s = (sq *)b;
    pthread_rwlock_rdlock(&s->life);
    bs_art_rc out = BS_ART_BROKEN;
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        bind_key(s->w_remove, key, v);
        int rc = sqlite3_step(s->w_remove);
        int reset = sqlite3_reset(s->w_remove);
        sqlite3_clear_bindings(s->w_remove);
        pthread_mutex_unlock(&s->wlock);
        out = rc == SQLITE_DONE ? BS_ART_OK : rc_of(reset != SQLITE_OK ? reset : rc);
    }
    pthread_rwlock_unlock(&s->life);
    return out;
}

/* One integer from the writer (under its lock); -1 on failure, *rc set. */
static long long query_int(sq *s, const char *sql, int *rc)
{
    sqlite3_stmt *st = NULL;
    long long v = -1;
    *rc = sqlite3_prepare_v2(s->w, sql, -1, &st, NULL);
    if (*rc == SQLITE_OK) {
        *rc = sqlite3_step(st);
        if (*rc == SQLITE_ROW) {
            v = sqlite3_column_type(st, 0) == SQLITE_NULL ? 0 : sqlite3_column_int64(st, 0);
            *rc = SQLITE_OK;
        } else if (*rc == SQLITE_DONE) {
            v = 0;
            *rc = SQLITE_OK;
        }
    }
    sqlite3_finalize(st);
    return v;
}

static bool sq_import_done(bs_art_backend *b)
{
    sq *s = (sq *)b;
    pthread_rwlock_rdlock(&s->life);
    bool done = false;
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        int rc;
        done = query_int(s, "SELECT v FROM meta WHERE k = 'imported'", &rc) > 0;
        pthread_mutex_unlock(&s->wlock);
    }
    pthread_rwlock_unlock(&s->life);
    return done;
}

static bs_art_rc sq_set_import_done(bs_art_backend *b)
{
    sq *s = (sq *)b;
    pthread_rwlock_rdlock(&s->life);
    bs_art_rc out = BS_ART_BROKEN;
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        int rc = exec(s->w, "INSERT OR REPLACE INTO meta(k, v) VALUES ('imported', '1')");
        pthread_mutex_unlock(&s->wlock);
        out = rc == SQLITE_OK ? BS_ART_OK : rc_of(rc);
    }
    pthread_rwlock_unlock(&s->life);
    return out;
}

static bs_art_rc sq_usage(bs_art_backend *b, size_t *entries, long long *file_bytes)
{
    sq *s = (sq *)b;
    *entries = 0;
    *file_bytes = 0;
    pthread_rwlock_rdlock(&s->life);
    bs_art_rc out = BS_ART_BROKEN;
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        int rc, rc2, rc3;
        /* count(*) walks the (key, variant) index, not the rows. */
        long long n = query_int(s, "SELECT count(*) FROM art", &rc);
        long long pages = query_int(s, "PRAGMA page_count", &rc2);
        long long page = query_int(s, "PRAGMA page_size", &rc3);
        pthread_mutex_unlock(&s->wlock);
        int bad = rc ? rc : rc2 ? rc2 : rc3;
        if (!bad) {
            *entries = (size_t)n;
            *file_bytes = pages * page;
        }
        out = bad ? rc_of(bad) : BS_ART_OK;
    }
    pthread_rwlock_unlock(&s->life);
    return out;
}

static void sq_idle(bs_art_backend *b)
{
    sq *s = (sq *)b;
    pthread_rwlock_rdlock(&s->life);
    if (!s->closed) {
        pthread_mutex_lock(&s->wlock);
        int rc, rc2;
        long long free_pages = query_int(s, "PRAGMA freelist_count", &rc);
        long long page = query_int(s, "PRAGMA page_size", &rc2);
        if (!rc && !rc2 && free_pages * page > VACUUM_FREE_BYTES) {
            uint64_t t0 = bs_art_io_now();
            exec(s->w, "PRAGMA incremental_vacuum");
            BS_LOG_I("art", "art store: gave back %.1f MB of free pages in %.1f ms", free_pages * page / 1048576.0,
                     (double)(bs_art_io_now() - t0) / 1e6);
        }
        pthread_mutex_unlock(&s->wlock);
    }
    pthread_rwlock_unlock(&s->life);
}

static void sq_quarantine(bs_art_backend *b)
{
    sq *s = (sq *)b;
    pthread_rwlock_wrlock(&s->life);
    if (!s->closed) {
        s->closed = true;
        close_readers(s);
        finalize_writer(s);
        set_aside(s->path);
    }
    pthread_rwlock_unlock(&s->life);
}

const bs_art_backend_ops bs_art_sqlite_ops = {
    .open = sq_open,
    .close = sq_close,
    .reader_open = sq_reader_open,
    .reader_close = sq_reader_close,
    .get = sq_get,
    .have = sq_have,
    .put = sq_put,
    .import = sq_import,
    .remove = sq_remove,
    .import_done = sq_import_done,
    .set_import_done = sq_set_import_done,
    .usage = sq_usage,
    .idle = sq_idle,
    .quarantine = sq_quarantine,
    .file_name = DB_NAME,
};
