/* The art store's policy (ticket 37b); see art_store.h. */
#include "platform/art_store.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/art_codec.h"
#include "platform/art_io.h"
#include "platform/art_store_backend.h"
#include "platform/platform.h"

#define QUEUE_MAX 512             /* imports waiting, at most; more are dropped (the next miss asks again) */
#define QUEUE_BYTES (64u << 20)   /* their bytes, at most */
#define BATCH 32                  /* variants imported in one transaction */
#define FAIL_LINES 5              /* store write failures logged, at most */

const char *const bs_art_store_names[BS_ART_STORE_KINDS] = {"files", "sqlite", "pack"};

/* The one-file backends this build has, by kind. */
static const bs_art_backend_ops *backend_ops(bs_art_store_kind kind)
{
    return kind == BS_ART_STORE_SQLITE ? &bs_art_sqlite_ops : kind == BS_ART_STORE_PACK ? &bs_art_pack_ops : NULL;
}

bool bs_art_store_parse(const char *value, bs_art_store_kind *out)
{
    *out = BS_ART_STORE_FILES;
    if (!value || !*value)
        return true;
    for (int k = 0; k < BS_ART_STORE_KINDS; k++) {
        if (strcmp(value, bs_art_store_names[k]) == 0) {
            *out = (bs_art_store_kind)k;
            return true;
        }
    }
    return false;
}

/* ---- Keys and file names ---------------------------------------------------- */

static const char *const variant_suffix[BS_ART_VARIANT_COUNT] = {"card.jpg", "backdrop.jpg", "logo.png",
                                                                        "card2.jpg"};

void bs_art_key(const char *handle, char key[BS_ART_KEY_MAX])
{
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char *p = (const unsigned char *)handle; *p; p++)
        h = (h ^ *p) * 1099511628211ull;
    char safe[96];
    size_t n = 0;
    for (const char *p = handle; *p && n < sizeof safe - 1; p++) {
        char c = *p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        safe[n++] = ok ? c : '_';
    }
    safe[n] = '\0';
    snprintf(key, BS_ART_KEY_MAX, "%s-%016llx", safe, (unsigned long long)h);
}

const char *bs_art_variant_suffix(bs_art_variant v) { return variant_suffix[v]; }

char *bs_art_key_path(const char *art_dir, const char *key, bs_art_variant v)
{
    return bs_xasprintf("%s/%s.%s", art_dir, key, variant_suffix[v]);
}

bool bs_art_parse_name(const char *name, char key[BS_ART_KEY_MAX], bs_art_variant *v)
{
    /* A key has no '.', so the first one ends it. */
    const char *dot = strchr(name, '.');
    size_t n = dot ? (size_t)(dot - name) : 0;
    if (!n || n >= BS_ART_KEY_MAX)
        return false;
    for (int i = 0; i < BS_ART_VARIANT_COUNT; i++) {
        if (strcmp(dot + 1, variant_suffix[i]) == 0) {
            memcpy(key, name, n);
            key[n] = '\0';
            *v = (bs_art_variant)i;
            return true;
        }
    }
    return false;
}

/* ---- The store -------------------------------------------------------------- */

typedef struct import_job {
    bs_art_item item; /* data NULL: read the file */
    struct import_job *next;
} import_job;

struct bs_art_store {
    char *dir;
    bs_art_store_kind asked;
    bs_art_backend *b; /* NULL: files only */
    int fallen;        /* 1 once the backend broke (atomic) */
    int fail_lines;    /* store write failures logged (atomic) */
    /* A file read for an import and its insert, against removes: an import
     * never brings back a variant a forget has just deleted. */
    pthread_mutex_t import_lock;
    pthread_mutex_t q_lock;
    pthread_cond_t q_work, q_idle;
    import_job *q_head, *q_tail;
    size_t q_n, q_bytes;
    bool bulk, busy, stop;
    pthread_t thread;
    bool threaded;
    /* Counts (atomic) and the one-off times. */
    size_t hits, misses, imported;
    double open_ms, index_ms, import_ms;
    bool import_done, fell_back;
};

struct bs_art_store_reader {
    bs_art_store *s;
    void *br; /* the backend's reader, or NULL */
};

static pthread_mutex_t current_lock = PTHREAD_MUTEX_INITIALIZER;
static bs_art_store *current; /* the open store, for bs_art_store_read_current */

static char *shown(const char *path) { return bs_path_display(bs_host_fs()->path_style, path); }

static bs_art_backend *live(bs_art_store *s)
{
    return s->b && !__atomic_load_n(&s->fallen, __ATOMIC_ACQUIRE) ? s->b : NULL;
}

/* The backend said BS_ART_BROKEN: the files serve from now on. */
static void broke(bs_art_store *s)
{
    int expected = 0;
    if (!__atomic_compare_exchange_n(&s->fallen, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;
    BS_LOG_W("art", "art store %s is corrupt; the files serve the rest of this run", s->b->ops->file_name);
    s->b->ops->quarantine(s->b);
    pthread_mutex_lock(&s->q_lock);
    s->fell_back = true;
    pthread_mutex_unlock(&s->q_lock);
}

static void count(size_t *n) { __atomic_fetch_add(n, 1, __ATOMIC_RELAXED); }

/* Queues an import (data copied; NULL: the import reads the file). */
static void enqueue(bs_art_store *s, const char *key, bs_art_variant v, const unsigned char *data, size_t len)
{
    if (!live(s))
        return;
    pthread_mutex_lock(&s->q_lock);
    if (!s->stop && s->q_n < QUEUE_MAX && s->q_bytes + len <= QUEUE_BYTES) {
        import_job *j = bs_xcalloc(1, sizeof *j);
        snprintf(j->item.key, sizeof j->item.key, "%s", key);
        j->item.v = v;
        if (data) {
            j->item.data = bs_xmalloc(len ? len : 1);
            memcpy(j->item.data, data, len);
            j->item.len = len;
        }
        if (s->q_tail)
            s->q_tail->next = j;
        else
            s->q_head = j;
        s->q_tail = j;
        s->q_n++;
        s->q_bytes += len;
        pthread_cond_signal(&s->q_work);
    }
    pthread_mutex_unlock(&s->q_lock);
}

/* Imports items (data NULL: read from the file; else only if the file is
 * still there), under the import lock. False if the store refused them.
 * Frees every item's data on every path, a fallen store's too: the callers
 * have taken the items off the queue (Codex PX-8). */
static bool import_items(bs_art_store *s, bs_art_item *items, size_t n)
{
    bs_art_backend *b = live(s);
    if (!b) {
        for (size_t i = 0; i < n; i++) {
            free(items[i].data);
            items[i].data = NULL;
        }
        return false;
    }
    pthread_mutex_lock(&s->import_lock);
    size_t keep = 0;
    for (size_t i = 0; i < n; i++) {
        bs_art_item *it = &items[i];
        if (!it->data) {
            if (bs_art_files_get(s->dir, it->key, it->v, &it->data, &it->len, NULL) != 0)
                continue;
        } else {
            long long size = 0;
            if (bs_art_files_size(s->dir, it->key, it->v, &size) != 0) { /* forgotten meanwhile */
                free(it->data);
                it->data = NULL;
                continue;
            }
        }
        bs_image_peek_size(it->data, it->len, &it->w, &it->h);
        if (keep != i) {
            items[keep] = *it;
            it->data = NULL;
        }
        keep++;
    }
    size_t added = 0;
    bs_art_rc rc = keep ? b->ops->import(b, items, keep, &added) : BS_ART_OK;
    pthread_mutex_unlock(&s->import_lock);
    for (size_t i = 0; i < n; i++) {
        free(items[i].data);
        items[i].data = NULL;
    }
    if (rc == BS_ART_BROKEN)
        broke(s);
    else if (rc == BS_ART_OK)
        __atomic_fetch_add(&s->imported, added, __ATOMIC_RELAXED);
    return rc == BS_ART_OK;
}

/* Every variant file in the art folder the store lacks, BATCH at a time.
 * True if it got to the end. */
static bool bulk_import(bs_art_store *s)
{
    uint64_t t0 = bs_art_io_now();
    size_t before = __atomic_load_n(&s->imported, __ATOMIC_RELAXED);
    bs_osfile_entry *list = NULL;
    size_t count_files = 0;
    int err = bs_osfile_list_files(s->dir, &list, &count_files);
    if (err) {
        char *p = shown(s->dir);
        BS_LOG_W("art", "art store: can't list %s (%s); nothing imported", p, strerror(err));
        free(p);
        return false;
    }
    bs_art_item batch[BATCH];
    size_t n = 0;
    bool whole = true;
    for (size_t i = 0; i <= count_files; i++) {
        bool last = i == count_files;
        if (!last) {
            pthread_mutex_lock(&s->q_lock);
            bool stop = s->stop;
            pthread_mutex_unlock(&s->q_lock);
            bs_art_backend *b = live(s);
            if (stop || !b) {
                whole = false;
                break;
            }
            bs_art_item it = {0};
            if (!bs_art_parse_name(list[i].name, it.key, &it.v))
                continue;
            bool have[BS_ART_VARIANT_COUNT];
            bs_art_rc rc = b->ops->have(b, it.key, have);
            if (rc == BS_ART_BROKEN) {
                broke(s);
                whole = false;
                break;
            }
            if (rc == BS_ART_OK && have[it.v])
                continue;
            batch[n++] = it;
        }
        if (n == BATCH || (last && n)) {
            whole = import_items(s, batch, n) && whole; /* a batch refused (busy, full): the next launch tries again */
            n = 0;
        }
    }
    bs_osfile_list_free(list, count_files);
    bs_art_backend *b = live(s);
    whole = whole && b && b->ops->set_import_done(b) == BS_ART_OK;
    double ms = (double)(bs_art_io_now() - t0) / 1e6;
    size_t added = __atomic_load_n(&s->imported, __ATOMIC_RELAXED) - before;
    pthread_mutex_lock(&s->q_lock);
    s->import_ms = ms;
    s->import_done = whole;
    pthread_mutex_unlock(&s->q_lock);
    if (whole)
        BS_LOG_I("art", "art store: imported %zu art file%s from the art folder in %.0f ms", added, added == 1 ? "" : "s",
                 ms);
    else
        BS_LOG_I("art", "art store: imported %zu art file%s in %.0f ms, then stopped; the next launch carries on", added,
                 added == 1 ? "" : "s", ms);
    return whole;
}

/* Takes up to BATCH queued imports (under q_lock). */
static size_t take_jobs(bs_art_store *s, bs_art_item *out)
{
    size_t n = 0;
    while (s->q_head && n < BATCH) {
        import_job *j = s->q_head;
        s->q_head = j->next;
        if (!s->q_head)
            s->q_tail = NULL;
        s->q_n--;
        s->q_bytes -= j->item.len;
        out[n++] = j->item;
        free(j);
    }
    return n;
}

static void *import_main(void *arg)
{
    bs_art_store *s = arg;
    bs_art_item batch[BATCH];
    pthread_mutex_lock(&s->q_lock);
    while (!s->stop) {
        size_t n = take_jobs(s, batch);
        if (n || s->bulk) {
            bool bulk = !n && s->bulk;
            s->bulk = s->bulk && !bulk;
            s->busy = true;
            pthread_mutex_unlock(&s->q_lock);
            if (bulk)
                bulk_import(s);
            else
                import_items(s, batch, n);
            pthread_mutex_lock(&s->q_lock);
            s->busy = false;
            continue;
        }
        pthread_cond_broadcast(&s->q_idle);
        pthread_cond_wait(&s->q_work, &s->q_lock);
    }
    pthread_cond_broadcast(&s->q_idle);
    pthread_mutex_unlock(&s->q_lock);
    return NULL;
}

bs_art_store *bs_art_store_open(const bs_art_store_options *opt)
{
    bs_art_store *s = bs_xcalloc(1, sizeof *s);
    s->dir = bs_xstrdup(opt->art_dir);
    s->asked = opt->kind;
    s->open_ms = s->index_ms = s->import_ms = -1;
    pthread_mutex_init(&s->import_lock, NULL);
    pthread_mutex_init(&s->q_lock, NULL);
    pthread_cond_init(&s->q_work, NULL);
    pthread_cond_init(&s->q_idle, NULL);
    const bs_fs_port *fs = bs_host_fs();
    fs->make_dirs(fs->self, s->dir, 0700); /* bs_artwork_create says if it can't */
    if (opt->kind != BS_ART_STORE_FILES) {
        const bs_art_backend_ops *ops = backend_ops(opt->kind);
        const char *store_dir = opt->store_dir ? opt->store_dir : opt->art_dir;
        if (!ops) {
            BS_LOG_W("art", "art store kind %d isn't in this build; the art files serve", (int)opt->kind);
        } else if (fs->make_dirs(fs->self, store_dir, 0700) == 0) {
            bool broken = false;
            s->b = ops->open(store_dir, &broken, &s->open_ms, &s->index_ms);
            s->fell_back = broken;
        }
        if (s->b) {
            s->import_done = s->b->ops->import_done(s->b);
            s->bulk = !s->import_done;
            BS_LOG_I("art", "art store: %s (%s, BIGSCREEN_EXP_ART_STORE), opened in %.1f ms, first queries %.1f ms; "
                            "the art files stay the source of truth%s",
                     bs_art_store_names[opt->kind], ops->file_name, s->open_ms, s->index_ms,
                     s->bulk ? "; importing them" : "");
            if (!opt->no_import_thread)
                s->threaded = pthread_create(&s->thread, NULL, import_main, s) == 0;
            if (!opt->no_import_thread && !s->threaded) {
                BS_LOG_W("art", "art store: couldn't start its import thread; misses are read from the files");
                s->stop = true; /* nothing would take the queue: enqueue nothing (PL-23) */
            }
        }
    }
    pthread_mutex_lock(&current_lock);
    current = s;
    pthread_mutex_unlock(&current_lock);
    return s;
}

void bs_art_store_close(bs_art_store *s)
{
    if (!s)
        return;
    pthread_mutex_lock(&current_lock);
    if (current == s)
        current = NULL;
    pthread_mutex_unlock(&current_lock);
    pthread_mutex_lock(&s->q_lock);
    s->stop = true;
    pthread_cond_broadcast(&s->q_work);
    pthread_mutex_unlock(&s->q_lock);
    if (s->threaded)
        pthread_join(s->thread, NULL);
    bs_art_item batch[BATCH];
    for (size_t n; (n = take_jobs(s, batch));)
        for (size_t i = 0; i < n; i++)
            free(batch[i].data);
    if (s->b) {
        BS_LOG_I("art", "art store %s: %zu reads from the store, %zu from the files, %zu art files imported this run%s",
                 bs_art_store_names[s->asked], s->hits, s->misses, s->imported,
                 s->fell_back ? " (corrupt: the files served after it broke)" : "");
        s->b->ops->close(s->b);
    }
    pthread_mutex_destroy(&s->import_lock);
    pthread_mutex_destroy(&s->q_lock);
    pthread_cond_destroy(&s->q_work);
    pthread_cond_destroy(&s->q_idle);
    free(s->dir);
    free(s);
}

bs_art_store_kind bs_art_store_kind_of(bs_art_store *s) { return live(s) ? s->asked : BS_ART_STORE_FILES; }

const char *bs_art_store_art_dir(const bs_art_store *s) { return s->dir; }

bs_art_store_reader *bs_art_store_reader_open(bs_art_store *s)
{
    bs_art_store_reader *r = bs_xcalloc(1, sizeof *r);
    r->s = s;
    bs_art_backend *b = live(s);
    if (b)
        r->br = b->ops->reader_open(b);
    return r;
}

void bs_art_store_reader_close(bs_art_store_reader *r)
{
    if (!r)
        return;
    if (r->br)
        r->s->b->ops->reader_close(r->s->b, r->br);
    free(r);
}

int bs_art_store_get(bs_art_store *s, bs_art_store_reader *r, const char *key, bs_art_variant v, unsigned char **data,
                     size_t *len, uint64_t *ns)
{
    bs_art_backend *b = live(s);
    if (b) {
        bs_art_rc rc = b->ops->get(b, r ? r->br : NULL, key, v, data, len, ns);
        if (rc == BS_ART_OK) {
            count(&s->hits);
            return 0;
        }
        if (rc == BS_ART_BROKEN)
            broke(s);
    }
    int err = bs_art_files_get(s->dir, key, v, data, len, ns);
    if (b) {
        count(&s->misses);
        if (!err)
            enqueue(s, key, v, *data, *len);
    }
    return err;
}

void bs_art_store_have(bs_art_store *s, const char *key, const bs_art_variant *v, int n, bool *have)
{
    bs_art_backend *b = live(s);
    bool in_store[BS_ART_VARIANT_COUNT] = {false};
    if (b) {
        bs_art_rc rc = b->ops->have(b, key, in_store);
        if (rc == BS_ART_BROKEN) {
            broke(s);
            b = NULL;
        }
    }
    for (int i = 0; i < n; i++) {
        have[i] = in_store[v[i]];
        if (have[i])
            continue;
        long long size = 0;
        have[i] = bs_art_files_size(s->dir, key, v[i], &size) == 0 && size > 0;
        if (have[i] && b)
            enqueue(s, key, v[i], NULL, 0);
    }
}

bool bs_art_store_put(bs_art_store *s, const char *key, bs_art_variant v, const unsigned char *data, size_t len, int w,
                      int h, char **error)
{
    *error = NULL;
    if (!bs_art_files_put(s->dir, key, v, data, len, error))
        return false;
    bs_art_backend *b = live(s);
    if (b) {
        bs_art_rc rc = b->ops->put(b, key, v, data, len, w, h);
        if (rc == BS_ART_BROKEN)
            broke(s);
        else if (rc != BS_ART_OK && __atomic_fetch_add(&s->fail_lines, 1, __ATOMIC_RELAXED) < FAIL_LINES)
            BS_LOG_W("art", "art store: couldn't store %s.%s; it is read from its file", key, variant_suffix[v]);
    }
    return true;
}

int bs_art_store_remove(bs_art_store *s, const char *key, bs_art_variant v)
{
    pthread_mutex_lock(&s->import_lock);
    int err = bs_art_files_remove(s->dir, key, v);
    bs_art_backend *b = live(s);
    bs_art_rc rc = b ? b->ops->remove(b, key, v) : BS_ART_OK;
    pthread_mutex_unlock(&s->import_lock);
    if (rc == BS_ART_BROKEN)
        broke(s);
    return err;
}

int bs_art_store_usage(bs_art_store *s, size_t *files, long long *bytes)
{
    return bs_osfile_dir_usage(s->dir, files, bytes);
}

void bs_art_store_idle(bs_art_store *s)
{
    bs_art_backend *b = live(s);
    if (!b)
        return;
    size_t entries = 0;
    long long file_bytes = 0;
    bs_art_rc rc = b->ops->usage(b, &entries, &file_bytes);
    if (rc == BS_ART_BROKEN) {
        broke(s);
        return;
    }
    if (rc == BS_ART_OK)
        BS_LOG_I("art", "art store %s: %zu variants in a %.1f MB file", b->ops->file_name, entries,
                 file_bytes / 1048576.0);
    b->ops->idle(b);
}

/* ---- Import and counts ------------------------------------------------------ */

void bs_art_store_import_now(bs_art_store *s)
{
    pthread_mutex_lock(&s->q_lock);
    bool bulk = s->bulk && !s->threaded;
    if (bulk)
        s->bulk = false;
    pthread_mutex_unlock(&s->q_lock);
    if (bulk)
        bulk_import(s);
    if (s->threaded) {
        bs_art_store_wait_import(s);
        return;
    }
    bs_art_item batch[BATCH];
    for (;;) {
        pthread_mutex_lock(&s->q_lock);
        size_t n = take_jobs(s, batch);
        pthread_mutex_unlock(&s->q_lock);
        if (!n)
            break;
        import_items(s, batch, n);
    }
}

void bs_art_store_wait_import(bs_art_store *s)
{
    pthread_mutex_lock(&s->q_lock);
    while (s->threaded && !s->stop && (s->q_head || s->bulk || s->busy))
        pthread_cond_wait(&s->q_idle, &s->q_lock);
    pthread_mutex_unlock(&s->q_lock);
}

void bs_art_store_read_stats(bs_art_store *s, bs_art_store_stats *out)
{
    pthread_mutex_lock(&s->q_lock);
    *out = (bs_art_store_stats){
        .asked = s->asked,
        .kind = bs_art_store_kind_of(s),
        .open_ms = s->open_ms,
        .index_ms = s->index_ms,
        .import_ms = s->import_ms,
        .import_done = s->import_done,
        .imported = __atomic_load_n(&s->imported, __ATOMIC_RELAXED),
        .hits = __atomic_load_n(&s->hits, __ATOMIC_RELAXED),
        .misses = __atomic_load_n(&s->misses, __ATOMIC_RELAXED),
        .fell_back = s->fell_back,
    };
    pthread_mutex_unlock(&s->q_lock);
}

bool bs_art_store_read_current(bs_art_store_stats *out)
{
    pthread_mutex_lock(&current_lock);
    bool there = current != NULL;
    if (there)
        bs_art_store_read_stats(current, out);
    pthread_mutex_unlock(&current_lock);
    return there;
}
