/*
 * The art store's pack backend (ticket 37b phase 2, option B): one
 * append-only file in the cache folder, art.v1.pack, and its saved index,
 * art.v1.idx.
 *
 * The pack: a 16-byte header {"BSARTPK1", version, generation}, then
 * records, each
 *
 *   {magic, crc32, key_len, variant, kind, w, h, data_len} key bytes
 *
 * (a 24-byte little-endian header; the CRC covers everything after it,
 * key and bytes included). A record is an image (kind 0), a tombstone for a
 * forget (1), or the bulk import's marker (2). An entry is written once and
 * never updated (a handle changes with its image), so a replace or a
 * forget just leaves dead bytes behind.
 *
 * The index lives in memory: a hash from (key, variant) to the record's
 * offset. It is saved as art.v1.idx (bs_osfile_replace) at idle, after the
 * bulk import and at close, with the pack length it covers; the pack is
 * flushed to the disk (fsync / FlushFileBuffers) first, so every byte the
 * idx covers is there after a crash. At open the idx is loaded and only the
 * pack's tail past it is scanned; a torn or bad-CRC record ends the scan
 * and the pack is cut there. A missing or stale idx means a scan of the
 * whole pack.
 *
 * Writes: the record is built (and its CRC taken) outside the lock, then
 * appended with one positional write under the append lock; no flush per
 * record. Reads: an index lookup (the timing block's open), then one
 * positional read of exactly the image's bytes (read). Each loader thread
 * has its own handle (Windows serialises I/O on one synchronous handle);
 * the rest share the writer's.
 *
 * Compaction: once the dead bytes pass 25% of the pack and 32 MB, idle
 * copies the live records into art.v1.<gen+1>.pack (written as .tmp, then
 * renamed), swaps every handle over under `life`, and deletes the old
 * pack. Open takes the newest generation and deletes the rest.
 *
 * A bad header (not a pack) is corrupt: renamed to <name>.bad, and the
 * files serve the run, as with SQLite.
 *
 * Locks, in this order: `alock` (appends, the pack's length, the idx save,
 * compaction), `life` (shared by every call; exclusive for the swap and
 * the quarantine), `ilock` (the hash).
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/art_io.h"
#include "platform/art_store_backend.h"
#include "platform/platform.h"

#define PACK_STEM "art.v1"
#define PACK_NAME "art.v1.pack"
#define IDX_NAME "art.v1.idx"
#define PACK_MAGIC "BSARTPK1"
#define IDX_MAGIC "BSARTIX1"
#define VERSION 1u
#define HDR_LEN 16
#define REC_MAGIC 0x31524142u /* "BAR1" */
#define REC_HDR 24
#define IDX_HDR 48
#define IDX_ENTRY 24
#define MAX_DATA (64u << 20) /* an image's bytes, at most (sanity for the scan) */
#define SCAN_BUF (4u << 20)
#define FILE_MODE 0666 /* as the art files */

enum { KIND_DATA, KIND_TOMB, KIND_MARK };

long long bs_art_pack_compact_dead = 32ll << 20;
void (*bs_art_pack_compact_swap_hook)(void) = NULL;

/* ---- CRC-32 (IEEE, reflected), slicing by 8 ----------------------------------------- */

static uint32_t crc_table[8][256];
static pthread_once_t crc_once = PTHREAD_ONCE_INIT;

static void crc_init(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[0][i] = c;
    }
    for (uint32_t i = 0; i < 256; i++)
        for (int t = 1; t < 8; t++)
            crc_table[t][i] = (crc_table[t - 1][i] >> 8) ^ crc_table[0][crc_table[t - 1][i] & 0xff];
}

/* crc is the running value (0 to start). */
static uint32_t crc32_add(uint32_t crc, const unsigned char *p, size_t n)
{
    pthread_once(&crc_once, crc_init);
    crc = ~crc;
    while (n >= 8) {
        uint32_t a = crc ^ ((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
        crc = crc_table[7][a & 0xff] ^ crc_table[6][(a >> 8) & 0xff] ^ crc_table[5][(a >> 16) & 0xff] ^
              crc_table[4][a >> 24] ^ crc_table[3][p[4]] ^ crc_table[2][p[5]] ^ crc_table[1][p[6]] ^
              crc_table[0][p[7]];
        p += 8;
        n -= 8;
    }
    while (n--)
        crc = crc_table[0][(crc ^ *p++) & 0xff] ^ (crc >> 8);
    return ~crc;
}

/* ---- Little-endian fields ------------------------------------------------------------ */

static void put16(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}
static void put64(unsigned char *p, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}
static uint32_t get16(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t get32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t get64(const unsigned char *p) { return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32; }

/* A record's header, parsed. */
typedef struct rec {
    uint32_t crc, key_len, v, kind, w, h, data_len;
} rec;

static long long rec_len(const rec *r) { return REC_HDR + (long long)r->key_len + r->data_len; }

/* The header's fields; false if they can't be a record. */
static bool parse_rec(const unsigned char *p, rec *r)
{
    if (get32(p) != REC_MAGIC)
        return false;
    *r = (rec){.crc = get32(p + 4), .key_len = get16(p + 8), .v = p[10], .kind = p[11], .w = get32(p + 12),
               .h = get32(p + 16), .data_len = get32(p + 20)};
    if (r->kind == KIND_MARK)
        return r->key_len == 0 && r->data_len == 0;
    if (r->kind != KIND_DATA && r->kind != KIND_TOMB)
        return false;
    return r->key_len > 0 && r->key_len < BS_ART_KEY_MAX && r->v < BS_ART_VARIANT_COUNT &&
           r->data_len <= MAX_DATA && (r->kind == KIND_DATA || r->data_len == 0);
}

/* A whole record in one malloc'd buffer, its CRC taken. */
static unsigned char *build_rec(unsigned kind, const char *key, bs_art_variant v, const unsigned char *data,
                                size_t len, int w, int h, size_t *out_len)
{
    size_t klen = key ? strlen(key) : 0;
    size_t n = REC_HDR + klen + len;
    unsigned char *b = bs_xmalloc(n);
    put32(b, REC_MAGIC);
    put16(b + 8, (uint32_t)klen);
    b[10] = (unsigned char)v;
    b[11] = (unsigned char)kind;
    put32(b + 12, (uint32_t)(w > 0 ? w : 0));
    put32(b + 16, (uint32_t)(h > 0 ? h : 0));
    put32(b + 20, (uint32_t)len);
    if (klen)
        memcpy(b + REC_HDR, key, klen);
    if (len)
        memcpy(b + REC_HDR + klen, data, len);
    put32(b + 4, crc32_add(0, b + 8, n - 8));
    *out_len = n;
    return b;
}

/* ---- The index: open addressing, linear probing ---------------------------------------- */

typedef struct entry {
    char *key; /* NULL: an empty slot */
    uint64_t hash;
    long long off; /* the record's */
    uint32_t data_len, key_len, w, h;
    unsigned v;
} entry;

typedef struct pk_index {
    entry *slots;
    size_t cap, n; /* cap a power of two */
} pk_index;

static long long entry_rec_len(const entry *e) { return REC_HDR + (long long)e->key_len + e->data_len; }
static long long entry_data_off(const entry *e) { return e->off + REC_HDR + e->key_len; }

static uint64_t hash_of(const char *key, size_t klen, unsigned v)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < klen; i++)
        h = (h ^ (unsigned char)key[i]) * 1099511628211ull;
    h = (h ^ v) * 1099511628211ull;
    return h ^ (h >> 29);
}

static entry *ix_find(const pk_index *ix, const char *key, size_t klen, unsigned v)
{
    if (!ix->cap)
        return NULL;
    uint64_t h = hash_of(key, klen, v);
    for (size_t i = h & (ix->cap - 1);; i = (i + 1) & (ix->cap - 1)) {
        entry *e = &ix->slots[i];
        if (!e->key)
            return NULL;
        if (e->hash == h && e->v == v && e->key_len == klen && memcmp(e->key, key, klen) == 0)
            return e;
    }
}

static void ix_place(pk_index *ix, entry e)
{
    for (size_t i = e.hash & (ix->cap - 1);; i = (i + 1) & (ix->cap - 1)) {
        if (!ix->slots[i].key) {
            ix->slots[i] = e;
            return;
        }
    }
}

static void ix_grow(pk_index *ix)
{
    pk_index old = *ix;
    ix->cap = old.cap ? old.cap * 2 : 1024;
    ix->slots = bs_xcalloc(ix->cap, sizeof *ix->slots);
    for (size_t i = 0; i < old.cap; i++)
        if (old.slots[i].key)
            ix_place(ix, old.slots[i]);
    free(old.slots);
}

/* Adds or replaces; the replaced record's length, or 0. */
static long long ix_set(pk_index *ix, const char *key, size_t klen, unsigned v, long long off, uint32_t data_len,
                        uint32_t w, uint32_t h)
{
    entry *e = ix_find(ix, key, klen, v);
    if (e) {
        long long old = entry_rec_len(e);
        e->off = off, e->data_len = data_len, e->w = w, e->h = h;
        return old;
    }
    if ((ix->n + 1) * 10 > ix->cap * 7)
        ix_grow(ix);
    char *k = bs_xmalloc(klen + 1);
    memcpy(k, key, klen);
    k[klen] = '\0';
    ix_place(ix, (entry){.key = k, .hash = hash_of(key, klen, v), .off = off, .data_len = data_len,
                         .key_len = (uint32_t)klen, .w = w, .h = h, .v = v});
    ix->n++;
    return 0;
}

/* Deletes (backward shift); the record's length, or -1 if it wasn't there. */
static long long ix_del(pk_index *ix, const char *key, size_t klen, unsigned v)
{
    entry *e = ix_find(ix, key, klen, v);
    if (!e)
        return -1;
    long long old = entry_rec_len(e);
    free(e->key);
    size_t mask = ix->cap - 1, hole = (size_t)(e - ix->slots);
    ix->slots[hole].key = NULL;
    for (size_t i = (hole + 1) & mask; ix->slots[i].key; i = (i + 1) & mask) {
        size_t home = ix->slots[i].hash & mask;
        /* Moves back if its home isn't in (hole, i]. */
        bool stays = hole < i ? (home > hole && home <= i) : (home > hole || home <= i);
        if (!stays) {
            ix->slots[hole] = ix->slots[i];
            ix->slots[i].key = NULL;
            hole = i;
        }
    }
    ix->n--;
    return old;
}

static void ix_free(pk_index *ix)
{
    for (size_t i = 0; i < ix->cap; i++)
        free(ix->slots[i].key);
    free(ix->slots);
    *ix = (pk_index){0};
}

/* ---- The backend ------------------------------------------------------------------------- */

typedef struct pk_reader {
    bs_osfile_fd *fd; /* NULL until opened, and after a swap or the quarantine */
    unsigned gen;
    struct pk_reader *next;
} pk_reader;

typedef struct pk {
    bs_art_backend base;
    char *dir, *path, *idx_path;
    unsigned gen;
    pthread_mutex_t alock;
    pthread_rwlock_t life;
    bool closed; /* quarantined (under life, exclusively) */
    bs_osfile_fd *w;
    /* Under alock. */
    long long end;       /* the pack's length */
    long long last_off;  /* the last record's offset (0: none) */
    long long dead;      /* bytes no entry points at */
    long long saved_end; /* what the idx on disk covers; -1 = nothing saved */
    bool import_done;
    pthread_mutex_t ilock;
    pk_index ix;
    pthread_mutex_t rlock;
    pk_reader *readers;
} pk;

static char *shown(const char *path) { return bs_path_display(bs_host_fs()->path_style, path); }

static char *pack_path(const char *dir, unsigned gen)
{
    if (!gen)
        return bs_path_join(bs_host_fs()->path_style, dir, PACK_NAME);
    char name[48];
    snprintf(name, sizeof name, PACK_STEM ".%u.pack", gen);
    return bs_path_join(bs_host_fs()->path_style, dir, name);
}

/* "art.v1.pack" is 0, "art.v1.<n>.pack" n; false for anything else. */
static bool parse_gen(const char *name, unsigned *gen)
{
    if (strcmp(name, PACK_NAME) == 0) {
        *gen = 0;
        return true;
    }
    const char *p = name + strlen(PACK_STEM ".");
    if (strncmp(name, PACK_STEM ".", strlen(PACK_STEM ".")) != 0 || *p < '1' || *p > '9')
        return false;
    unsigned long n = 0;
    while (*p >= '0' && *p <= '9' && n < 100000000ul)
        n = n * 10 + (unsigned long)(*p++ - '0');
    if (strcmp(p, ".pack") != 0)
        return false;
    *gen = (unsigned)n;
    return true;
}

/* The newest generation in `dir`; older ones (a compaction cut short
 * after its rename) and leftover temp files are deleted. */
static unsigned find_gen(const char *dir)
{
    bs_osfile_entry *list = NULL;
    size_t n = 0;
    unsigned best = 0;
    if (bs_osfile_list_files(dir, &list, &n) != 0)
        return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned g;
        if (parse_gen(list[i].name, &g) && g > best)
            best = g;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned g;
        size_t len = strlen(list[i].name);
        bool old = parse_gen(list[i].name, &g) && g != best;
        bool tmp = strncmp(list[i].name, PACK_STEM ".", strlen(PACK_STEM ".")) == 0 && len > 9 &&
                   strcmp(list[i].name + len - 9, ".pack.tmp") == 0;
        if (old || tmp) {
            char *p = bs_path_join(bs_host_fs()->path_style, dir, list[i].name);
            bs_osfile_remove(p);
            free(p);
        }
    }
    bs_osfile_list_free(list, n);
    return best;
}

/* PL-13: broken packs set aside (art.v1.pack.bad, art.v1.<n>.pack.bad),
 * each as large as the art cache, are deleted at the next good open but
 * the newest (by its last write; the one a report would ask about). */
static void drop_old_bad(const char *dir)
{
    bs_osfile_entry *list = NULL;
    size_t n = 0;
    if (bs_osfile_list_files(dir, &list, &n) != 0)
        return;
    const size_t stem = strlen(PACK_STEM "."), tail = strlen(".pack.bad");
    bool *bad = bs_xcalloc(n + 1, sizeof *bad);
    size_t newest = n;
    for (size_t i = 0; i < n; i++) {
        size_t len = strlen(list[i].name);
        /* "art.v1" + ".pack.bad" at the least, the generation between */
        bad[i] = strncmp(list[i].name, PACK_STEM ".", stem) == 0 && len + 1 >= stem + tail &&
                 strcmp(list[i].name + len - tail, ".pack.bad") == 0;
        if (bad[i] && (newest == n || list[i].mtime > list[newest].mtime ||
                       (list[i].mtime == list[newest].mtime && strcmp(list[i].name, list[newest].name) > 0)))
            newest = i;
    }
    for (size_t i = 0; i < n; i++) {
        if (bad[i] && i != newest) {
            char *p = bs_path_join(bs_host_fs()->path_style, dir, list[i].name);
            bs_osfile_remove(p);
            free(p);
        }
    }
    free(bad);
    bs_osfile_list_free(list, n);
}

static void write_header(unsigned char *h, unsigned gen)
{
    memcpy(h, PACK_MAGIC, 8);
    put32(h + 8, VERSION);
    put32(h + 12, gen);
}

/* Moves a broken pack aside (nothing has it open) and drops its idx. */
static void set_aside(pk *s)
{
    char *bad = bs_xasprintf("%s.bad", s->path);
    int err = bs_osfile_rename(s->path, bad);
    char *p = shown(bad);
    if (err)
        BS_LOG_W("art", "couldn't move the broken art store to %s: %s", p, strerror(err));
    else
        BS_LOG_W("art", "the broken art store is now %s; the next launch imports the art again", p);
    free(p);
    free(bad);
    bs_osfile_remove(s->idx_path);
}

/* Applies one record at `off` to the index (the scan, and a compaction's
 * catch-up). */
static void apply(pk *s, pk_index *ix, const rec *r, const unsigned char *key, long long off)
{
    long long n = rec_len(r);
    if (r->kind == KIND_DATA) {
        s->dead += ix_set(ix, (const char *)key, r->key_len, r->v, off, r->data_len, r->w, r->h);
    } else if (r->kind == KIND_TOMB) {
        long long old = ix_del(ix, (const char *)key, r->key_len, r->v);
        s->dead += n + (old > 0 ? old : 0);
    } else {
        s->import_done = true;
        s->dead += n;
    }
    s->last_off = off;
}

/* Scans the records of `fd` from `from` to `size` into `ix`. Returns where
 * the good records end (a torn or bad record, or the end of the file). */
static long long scan(pk *s, bs_osfile_fd *fd, pk_index *ix, long long from, long long size, int *err)
{
    *err = 0;
    size_t cap = SCAN_BUF;
    unsigned char *buf = bs_xmalloc(cap);
    long long buf_off = from;
    size_t buf_len = 0;
    long long off = from;
    while (off < size) {
        /* The header, then the whole record, in the buffer. */
        size_t need = REC_HDR;
        rec r;
        bool ok = true;
        for (int pass = 0; pass < 2 && ok; pass++) {
            if (off + (long long)need > size) {
                ok = false;
                break;
            }
            if (off + (long long)need > buf_off + (long long)buf_len) {
                if (need > cap) {
                    cap = need;
                    free(buf);
                    buf = bs_xmalloc(cap);
                }
                buf_off = off;
                size_t want = cap;
                if ((long long)want > size - off)
                    want = (size_t)(size - off);
                *err = bs_osfile_pread(fd, buf, want, off, &buf_len);
                if (*err) {
                    free(buf);
                    return off;
                }
                if (buf_len < need) {
                    ok = false;
                    break;
                }
            }
            const unsigned char *p = buf + (off - buf_off);
            if (pass == 0) {
                ok = parse_rec(p, &r);
                if (ok)
                    need = (size_t)rec_len(&r);
            } else {
                ok = crc32_add(0, p + 8, need - 8) == r.crc;
            }
        }
        if (!ok)
            break;
        apply(s, ix, &r, buf + (off - buf_off) + REC_HDR, off);
        off += rec_len(&r);
    }
    free(buf);
    return off;
}

/* Loads art.v1.idx into s->ix if it matches the pack; the length it covers
 * (0: none). */
static long long load_idx(pk *s, long long size, const char **why)
{
    *why = NULL;
    FILE *f = bs_osfile_open_read(s->idx_path);
    if (!f) {
        *why = "no index";
        return 0;
    }
    unsigned char *buf = NULL;
    size_t n = 0, cap = 0;
    for (;;) {
        if (n == cap)
            buf = bs_xrealloc(buf, cap = cap ? cap * 2 : 1 << 20);
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (!got)
            break;
    }
    bool read_ok = !ferror(f);
    fclose(f);
    long long covers = 0;
    *why = "a damaged index";
    if (!read_ok || n < IDX_HDR + 4 || memcmp(buf, IDX_MAGIC, 8) != 0 || get32(buf + 8) != VERSION ||
        crc32_add(0, buf, n - 4) != get32(buf + n - 4))
        goto out;
    *why = "an index of another pack";
    long long len = (long long)get64(buf + 16), last = (long long)get64(buf + 24);
    if (get32(buf + 12) != s->gen || len < HDR_LEN || (len > HDR_LEN && last < HDR_LEN))
        goto out;
    *why = "an index past the pack's end (a torn pack)";
    if (len > size)
        goto out;
    *why = "an index of another pack";
    /* The record that ends where the idx stops must still be there. */
    if (len > HDR_LEN) {
        unsigned char h[REC_HDR];
        size_t got = 0;
        rec r;
        if (bs_osfile_pread(s->w, h, REC_HDR, last, &got) != 0 || got < REC_HDR || !parse_rec(h, &r) ||
            last + rec_len(&r) != len)
            goto out;
    }
    *why = "a damaged index";
    size_t count = get32(buf + 40), at = IDX_HDR;
    pk_index ix = {0};
    for (size_t i = 0; i < count; i++) {
        if (at + IDX_ENTRY > n - 4)
            break;
        const unsigned char *p = buf + at;
        uint32_t klen = get16(p + 20), v = p[22];
        long long off = (long long)get64(p);
        uint32_t dlen = get32(p + 8);
        if (at + IDX_ENTRY + klen > n - 4 || !klen || klen >= BS_ART_KEY_MAX || v >= BS_ART_VARIANT_COUNT ||
            off < HDR_LEN || off > len || REC_HDR + klen + (long long)dlen > len - off)
            break;
        ix_set(&ix, (const char *)p + IDX_ENTRY, klen, v, off, dlen, get32(p + 12), get32(p + 16));
        at += IDX_ENTRY + klen;
    }
    if (ix.n != count) {
        ix_free(&ix);
        goto out;
    }
    *why = NULL;
    s->ix = ix;
    s->last_off = len > HDR_LEN ? last : 0;
    s->dead = (long long)get64(buf + 32);
    s->import_done = get32(buf + 44) & 1;
    covers = len;
out:
    free(buf);
    return covers;
}

/* Writes art.v1.idx for the pack as it is (alock held; ilock taken here).
 * The pack is flushed first, so all the idx covers is on the disk. */
static int save_idx(pk *s)
{
    int err = bs_osfile_fd_sync(s->w);
    if (err)
        return err;
    pthread_mutex_lock(&s->ilock);
    size_t n = IDX_HDR + 4;
    for (size_t i = 0; i < s->ix.cap; i++)
        if (s->ix.slots[i].key)
            n += IDX_ENTRY + s->ix.slots[i].key_len;
    unsigned char *buf = bs_xcalloc(1, n);
    memcpy(buf, IDX_MAGIC, 8);
    put32(buf + 8, VERSION);
    put32(buf + 12, s->gen);
    put64(buf + 16, (uint64_t)s->end);
    put64(buf + 24, (uint64_t)s->last_off);
    put64(buf + 32, (uint64_t)s->dead);
    put32(buf + 40, (uint32_t)s->ix.n);
    put32(buf + 44, s->import_done ? 1 : 0);
    size_t at = IDX_HDR;
    for (size_t i = 0; i < s->ix.cap; i++) {
        const entry *e = &s->ix.slots[i];
        if (!e->key)
            continue;
        unsigned char *p = buf + at;
        put64(p, (uint64_t)e->off);
        put32(p + 8, e->data_len);
        put32(p + 12, e->w);
        put32(p + 16, e->h);
        put16(p + 20, e->key_len);
        p[22] = (unsigned char)e->v;
        memcpy(p + IDX_ENTRY, e->key, e->key_len);
        at += IDX_ENTRY + e->key_len;
    }
    pthread_mutex_unlock(&s->ilock);
    put32(buf + at, crc32_add(0, buf, at));
    bs_osfile_replace r;
    err = bs_osfile_replace_begin(&r, s->idx_path, FILE_MODE);
    if (!err) {
        if (fwrite(buf, 1, n, r.file) != n) {
            err = errno ? errno : EIO;
            bs_osfile_replace_abort(&r);
        } else {
            err = bs_osfile_replace_commit(&r, true);
        }
    }
    free(buf);
    if (!err)
        s->saved_end = s->end;
    return err;
}

static void free_pk(pk *s)
{
    ix_free(&s->ix);
    pthread_mutex_destroy(&s->alock);
    pthread_rwlock_destroy(&s->life);
    pthread_mutex_destroy(&s->ilock);
    pthread_mutex_destroy(&s->rlock);
    free(s->dir);
    free(s->path);
    free(s->idx_path);
    free(s);
}

static bs_art_backend *pk_open(const char *dir, bool *broken, double *open_ms, double *index_ms)
{
    *broken = false;
    *open_ms = *index_ms = -1;
    pk *s = bs_xcalloc(1, sizeof *s);
    s->base.ops = &bs_art_pack_ops;
    s->dir = bs_xstrdup(dir);
    s->idx_path = bs_path_join(bs_host_fs()->path_style, dir, IDX_NAME);
    s->saved_end = -1;
    pthread_mutex_init(&s->alock, NULL);
    pthread_rwlock_init(&s->life, NULL);
    pthread_mutex_init(&s->ilock, NULL);
    pthread_mutex_init(&s->rlock, NULL);

    /* The open and the header's read: where Defender would scan the pack. */
    uint64_t t0 = bs_art_io_now();
    s->gen = find_gen(dir);
    s->path = pack_path(dir, s->gen);
    const char *step = "open";
    int err = bs_osfile_fd_open(s->path, true, FILE_MODE, &s->w);
    long long size = 0;
    unsigned char h[HDR_LEN];
    size_t got = 0;
    if (!err)
        err = bs_osfile_fd_size(s->w, &size);
    if (!err && size >= HDR_LEN) {
        step = "read";
        err = bs_osfile_pread(s->w, h, HDR_LEN, 0, &got);
        if (!err && (got < HDR_LEN || memcmp(h, PACK_MAGIC, 8) != 0 || get32(h + 8) != VERSION ||
                     get32(h + 12) != s->gen)) {
            char *p = shown(s->path);
            BS_LOG_W("art", "art store %s: not a pack of this version (bad header); the files serve this run", p);
            free(p);
            bs_osfile_fd_close(s->w);
            s->w = NULL;
            set_aside(s);
            *broken = true;
            free_pk(s);
            return NULL;
        }
    } else if (!err) {
        /* New, or a header torn while it was being made: start again. */
        step = "create";
        write_header(h, s->gen);
        err = bs_osfile_fd_truncate(s->w, 0);
        if (!err)
            err = bs_osfile_pwrite(s->w, h, HDR_LEN, 0);
        if (!err)
            err = bs_osfile_fd_sync(s->w);
        size = HDR_LEN;
        bs_osfile_remove(s->idx_path);
    }
    uint64_t t1 = bs_art_io_now();
    if (err) {
        char *p = shown(s->path);
        BS_LOG_W("art", "art store %s: can't %s: %s; the files serve this run", p, step, strerror(err));
        free(p);
        bs_osfile_fd_close(s->w);
        free_pk(s);
        return NULL;
    }

    /* The idx, then the tail it doesn't cover. */
    const char *why = NULL;
    long long from = load_idx(s, size, &why);
    if (!from) {
        ix_free(&s->ix);
        s->dead = s->last_off = 0;
        s->import_done = false;
        from = HDR_LEN;
    }
    s->saved_end = why ? -1 : from;
    int scan_err = 0;
    long long good = from < size ? scan(s, s->w, &s->ix, from, size, &scan_err) : size;
    s->end = good;
    if (scan_err) {
        char *p = shown(s->path);
        BS_LOG_W("art", "art store %s: can't read it: %s; the files serve this run", p, strerror(scan_err));
        free(p);
        bs_osfile_fd_close(s->w);
        free_pk(s);
        return NULL;
    }
    if (good < size) {
        int terr = bs_osfile_fd_truncate(s->w, good);
        BS_LOG_W("art", "art store: dropped %lld bytes of a torn or damaged record at the pack's end%s", size - good,
                 terr ? " (and couldn't cut them off; they are written over)" : "");
    }
    uint64_t t2 = bs_art_io_now();
    if (why && size > HDR_LEN)
        BS_LOG_I("art", "art store: %s, so the whole pack was read (%.1f MB in %.0f ms)", why, size / 1048576.0,
                 (double)(t2 - t1) / 1e6);
    else if (from < good)
        BS_LOG_I("art", "art store: read %lld bytes past its index", good - from);
    *open_ms = (double)(t1 - t0) / 1e6;
    *index_ms = (double)(t2 - t1) / 1e6;
    drop_old_bad(dir);
    return &s->base;
}

static void close_readers(pk *s)
{
    pthread_mutex_lock(&s->rlock);
    for (pk_reader *r = s->readers; r; r = r->next) {
        bs_osfile_fd_close(r->fd);
        r->fd = NULL;
    }
    pthread_mutex_unlock(&s->rlock);
}

static void pk_close(bs_art_backend *b)
{
    pk *s = (pk *)b;
    pthread_mutex_lock(&s->alock);
    if (!s->closed && s->saved_end != s->end) {
        int err = save_idx(s);
        if (err)
            BS_LOG_W("art", "art store: couldn't save its index (%s); the next launch reads the pack", strerror(err));
    }
    pthread_mutex_unlock(&s->alock);
    close_readers(s);
    pthread_mutex_lock(&s->rlock);
    for (pk_reader *r = s->readers, *next; r; r = next) {
        next = r->next;
        free(r);
    }
    s->readers = NULL;
    pthread_mutex_unlock(&s->rlock);
    bs_osfile_fd_close(s->w);
    free_pk(s);
}

static void *pk_reader_open(bs_art_backend *b)
{
    pk *s = (pk *)b;
    pthread_rwlock_rdlock(&s->life);
    pk_reader *r = NULL;
    if (!s->closed) {
        bs_osfile_fd *fd = NULL;
        int err = bs_osfile_fd_open(s->path, false, 0, &fd);
        if (!err) {
            r = bs_xcalloc(1, sizeof *r);
            r->fd = fd;
            r->gen = s->gen;
            pthread_mutex_lock(&s->rlock);
            r->next = s->readers;
            s->readers = r;
            pthread_mutex_unlock(&s->rlock);
        } else {
            BS_LOG_W("art", "art store: can't open a reader (%s); this loader shares the writer's handle",
                     strerror(err));
        }
    }
    pthread_rwlock_unlock(&s->life);
    return r;
}

static void pk_reader_close(bs_art_backend *b, void *reader)
{
    pk *s = (pk *)b;
    pk_reader *r = reader;
    if (!r)
        return;
    pthread_rwlock_rdlock(&s->life);
    pthread_mutex_lock(&s->rlock);
    for (pk_reader **p = &s->readers; *p; p = &(*p)->next) {
        if (*p == r) {
            *p = r->next;
            break;
        }
    }
    pthread_mutex_unlock(&s->rlock);
    bs_osfile_fd_close(r->fd);
    free(r);
    pthread_rwlock_unlock(&s->life);
}

static bs_art_rc pk_get(bs_art_backend *b, void *reader, const char *key, bs_art_variant v, unsigned char **data,
                        size_t *len, uint64_t *ns)
{
    pk *s = (pk *)b;
    pk_reader *r = reader;
    *data = NULL;
    *len = 0;
    pthread_rwlock_rdlock(&s->life);
    if (s->closed) {
        pthread_rwlock_unlock(&s->life);
        return BS_ART_BROKEN;
    }
    uint64_t t0 = bs_art_io_now();
    pthread_mutex_lock(&s->ilock);
    entry *e = ix_find(&s->ix, key, strlen(key), v);
    long long off = e ? entry_data_off(e) : 0;
    size_t n = e ? e->data_len : 0;
    pthread_mutex_unlock(&s->ilock);
    uint64_t t1 = bs_art_io_now();
    if (ns)
        ns[BS_ART_IO_OPEN] += t1 - t0;
    if (!e) {
        pthread_rwlock_unlock(&s->life);
        return BS_ART_MISS;
    }
    /* The loader's own handle, reopened after a compaction. */
    bs_osfile_fd *fd = s->w;
    if (r) {
        if (!r->fd || r->gen != s->gen) {
            bs_osfile_fd_close(r->fd);
            r->fd = NULL;
            if (bs_osfile_fd_open(s->path, false, 0, &r->fd) == 0)
                r->gen = s->gen;
        }
        if (r->fd)
            fd = r->fd;
    }
    unsigned char *buf = bs_xmalloc(n ? n : 1);
    size_t got = 0;
    int err = bs_osfile_pread(fd, buf, n, off, &got);
    if (ns)
        ns[BS_ART_IO_READ] += bs_art_io_now() - t1;
    pthread_rwlock_unlock(&s->life);
    if (err || got < n) {
        free(buf);
        /* Short: the pack was cut behind our back. */
        return err ? BS_ART_FAIL : BS_ART_BROKEN;
    }
    *data = buf;
    *len = n;
    return BS_ART_OK;
}

static bs_art_rc pk_have(bs_art_backend *b, const char *key, bool have[BS_ART_VARIANT_COUNT])
{
    pk *s = (pk *)b;
    size_t klen = strlen(key);
    pthread_rwlock_rdlock(&s->life);
    bool closed = s->closed;
    pthread_mutex_lock(&s->ilock);
    for (int i = 0; i < BS_ART_VARIANT_COUNT; i++)
        have[i] = !closed && ix_find(&s->ix, key, klen, (unsigned)i) != NULL;
    pthread_mutex_unlock(&s->ilock);
    pthread_rwlock_unlock(&s->life);
    return closed ? BS_ART_BROKEN : BS_ART_OK;
}

/* Appends `n` bytes of whole records (alock and life held). On failure the
 * pack is cut back, so a half record never stays. */
static bs_art_rc append(pk *s, const unsigned char *bytes, size_t n)
{
    int err = bs_osfile_pwrite(s->w, bytes, n, s->end);
    if (err) {
        bs_osfile_fd_truncate(s->w, s->end);
        return BS_ART_FAIL;
    }
    return BS_ART_OK;
}

/* The records in `bytes` (just appended at s->end) into the index (alock
 * and life held). */
static void index_appended(pk *s, const unsigned char *bytes, size_t n)
{
    pthread_mutex_lock(&s->ilock);
    for (size_t at = 0; at < n;) {
        rec r = {0};
        if (!parse_rec(bytes + at, &r))
            break; /* can't happen: we built them */
        apply(s, &s->ix, &r, bytes + at + REC_HDR, s->end + (long long)at);
        at += (size_t)rec_len(&r);
    }
    pthread_mutex_unlock(&s->ilock);
    s->end += (long long)n;
}

/* alock, then life shared; false (both released) once quarantined. */
static bool begin_write(pk *s)
{
    pthread_mutex_lock(&s->alock);
    pthread_rwlock_rdlock(&s->life);
    if (!s->closed)
        return true;
    pthread_rwlock_unlock(&s->life);
    pthread_mutex_unlock(&s->alock);
    return false;
}

static void end_write(pk *s)
{
    pthread_rwlock_unlock(&s->life);
    pthread_mutex_unlock(&s->alock);
}

static bs_art_rc pk_put(bs_art_backend *b, const char *key, bs_art_variant v, const unsigned char *data, size_t len,
                        int w, int h)
{
    pk *s = (pk *)b;
    if (len > MAX_DATA)
        return BS_ART_FAIL;
    size_t n = 0;
    unsigned char *bytes = build_rec(KIND_DATA, key, v, data, len, w, h, &n); /* outside the lock */
    bs_art_rc rc = BS_ART_BROKEN;
    if (begin_write(s)) {
        rc = append(s, bytes, n);
        if (rc == BS_ART_OK)
            index_appended(s, bytes, n);
        end_write(s);
    }
    free(bytes);
    return rc;
}

static bs_art_rc pk_import(bs_art_backend *b, const bs_art_item *items, size_t n, size_t *added)
{
    pk *s = (pk *)b;
    *added = 0;
    /* Those it lacks, built into one run of records outside the lock. A
     * put racing in between only leaves a duplicate (the same image). */
    bool *want = bs_xcalloc(n ? n : 1, sizeof *want);
    size_t total = 0, count = 0;
    pthread_rwlock_rdlock(&s->life);
    bool closed = s->closed;
    pthread_mutex_lock(&s->ilock);
    for (size_t i = 0; i < n && !closed; i++) {
        size_t klen = strlen(items[i].key);
        want[i] = items[i].len <= MAX_DATA && !ix_find(&s->ix, items[i].key, klen, items[i].v);
        for (size_t j = 0; j < i && want[i]; j++) /* the same variant twice in one batch */
            want[i] = !(want[j] && items[j].v == items[i].v && strcmp(items[j].key, items[i].key) == 0);
        if (want[i]) {
            total += REC_HDR + klen + items[i].len;
            count++;
        }
    }
    pthread_mutex_unlock(&s->ilock);
    pthread_rwlock_unlock(&s->life);
    if (closed) {
        free(want);
        return BS_ART_BROKEN;
    }
    if (!count) {
        free(want);
        return BS_ART_OK;
    }
    unsigned char *run = bs_xmalloc(total);
    size_t at = 0;
    for (size_t i = 0; i < n; i++) {
        if (!want[i])
            continue;
        size_t m = 0;
        unsigned char *one = build_rec(KIND_DATA, items[i].key, items[i].v, items[i].data, items[i].len, items[i].w,
                                       items[i].h, &m);
        memcpy(run + at, one, m);
        at += m;
        free(one);
    }
    free(want);
    bs_art_rc rc = BS_ART_BROKEN;
    if (begin_write(s)) {
        rc = append(s, run, total);
        if (rc == BS_ART_OK) {
            index_appended(s, run, total);
            *added = count;
        }
        end_write(s);
    }
    free(run);
    return rc;
}

static bs_art_rc pk_remove(bs_art_backend *b, const char *key, bs_art_variant v)
{
    pk *s = (pk *)b;
    size_t n = 0;
    unsigned char *tomb = build_rec(KIND_TOMB, key, v, NULL, 0, 0, 0, &n);
    bs_art_rc rc = BS_ART_BROKEN;
    if (begin_write(s)) {
        pthread_mutex_lock(&s->ilock);
        bool there = ix_find(&s->ix, key, strlen(key), v) != NULL;
        pthread_mutex_unlock(&s->ilock);
        rc = there ? append(s, tomb, n) : BS_ART_OK;
        if (there && rc == BS_ART_OK)
            index_appended(s, tomb, n);
        end_write(s);
    }
    free(tomb);
    return rc;
}

static bool pk_import_done(bs_art_backend *b)
{
    pk *s = (pk *)b;
    pthread_mutex_lock(&s->alock);
    bool done = s->import_done;
    pthread_mutex_unlock(&s->alock);
    return done;
}

/* The marker, then the idx (the bulk import is the biggest burst of
 * appends, and it runs on the store's own thread). */
static bs_art_rc pk_set_import_done(bs_art_backend *b)
{
    pk *s = (pk *)b;
    if (!begin_write(s))
        return BS_ART_BROKEN;
    bs_art_rc rc = BS_ART_OK;
    if (!s->import_done) {
        size_t n = 0;
        unsigned char *mark = build_rec(KIND_MARK, NULL, 0, NULL, 0, 0, 0, &n);
        rc = append(s, mark, n);
        if (rc == BS_ART_OK)
            index_appended(s, mark, n);
        free(mark);
    }
    if (rc == BS_ART_OK && s->saved_end != s->end)
        save_idx(s); /* a failure only costs the next launch a scan */
    end_write(s);
    return rc;
}

static bs_art_rc pk_usage(bs_art_backend *b, size_t *entries, long long *file_bytes)
{
    pk *s = (pk *)b;
    if (!begin_write(s))
        return BS_ART_BROKEN;
    pthread_mutex_lock(&s->ilock);
    *entries = s->ix.n;
    pthread_mutex_unlock(&s->ilock);
    *file_bytes = s->end;
    end_write(s);
    return BS_ART_OK;
}

/* ---- Compaction ------------------------------------------------------------------------- */

static int by_offset(const void *a, const void *b)
{
    long long x = (*(const entry *const *)a)->off, y = (*(const entry *const *)b)->off;
    return x < y ? -1 : x > y;
}

/* Copies the live records into the next generation and swaps it in. Called
 * from idle with alock held and life shared; returns with the same held. */
static void compact(pk *s)
{
    uint64_t t0 = bs_art_io_now();
    unsigned gen = s->gen + 1;
    char *final = pack_path(s->dir, gen), *tmp = bs_xasprintf("%s.tmp", final);
    long long before = s->end, dead = s->dead;
    bs_osfile_fd *out = NULL;
    int err = bs_osfile_fd_open(tmp, true, FILE_MODE, &out);
    if (!err)
        err = bs_osfile_fd_truncate(out, 0);
    /* Live entries in pack order (writers are held off by alock; readers
     * carry on with the old pack). */
    entry **live = bs_xcalloc(s->ix.n ? s->ix.n : 1, sizeof *live);
    size_t n = 0;
    pthread_mutex_lock(&s->ilock);
    for (size_t i = 0; i < s->ix.cap; i++)
        if (s->ix.slots[i].key)
            live[n++] = &s->ix.slots[i];
    pthread_mutex_unlock(&s->ilock);
    qsort(live, n, sizeof *live, by_offset);
    pk_index nix = {0};
    unsigned char hdr[HDR_LEN];
    write_header(hdr, gen);
    long long at = HDR_LEN, last = 0;
    if (!err)
        err = bs_osfile_pwrite(out, hdr, HDR_LEN, 0);
    unsigned char *buf = NULL;
    size_t cap = 0;
    for (size_t i = 0; i < n && !err; i++) {
        const entry *e = live[i];
        size_t len = (size_t)entry_rec_len(e), got = 0;
        if (len > cap)
            buf = bs_xrealloc(buf, cap = len);
        err = bs_osfile_pread(s->w, buf, len, e->off, &got);
        if (!err && got < len)
            err = EIO;
        if (!err)
            err = bs_osfile_pwrite(out, buf, len, at);
        if (!err) {
            ix_set(&nix, e->key, e->key_len, e->v, at, e->data_len, e->w, e->h);
            last = at;
            at += (long long)len;
        }
    }
    free(buf);
    free(live);
    if (!err && s->import_done) {
        size_t m = 0;
        unsigned char *mark = build_rec(KIND_MARK, NULL, 0, NULL, 0, 0, 0, &m);
        err = bs_osfile_pwrite(out, mark, m, at);
        free(mark);
        last = at;
        at += (long long)m;
    }
    if (!err)
        err = bs_osfile_fd_sync(out);
    bs_osfile_fd_close(out);
    if (!err)
        err = bs_osfile_rename(tmp, final);
    bs_osfile_fd *nw = NULL;
    if (!err)
        err = bs_osfile_fd_open(final, true, FILE_MODE, &nw);
    if (err) {
        BS_LOG_W("art", "art store: couldn't compact the pack (%s); it keeps its dead bytes", strerror(err));
        bs_osfile_remove(tmp);
        if (nw)
            bs_osfile_fd_close(nw);
        else
            bs_osfile_remove(final);
        ix_free(&nix);
        free(final);
        free(tmp);
        return;
    }
    /* The swap: every call waits; the loaders reopen on their next get. */
    pthread_rwlock_unlock(&s->life);
    if (bs_art_pack_compact_swap_hook)
        bs_art_pack_compact_swap_hook();
    pthread_rwlock_wrlock(&s->life);
    char *old = s->path;
    if (!s->closed) {
        close_readers(s);
        bs_osfile_fd_close(s->w);
        s->w = nw;
        s->path = final;
        s->gen = gen;
        pthread_mutex_lock(&s->ilock);
        ix_free(&s->ix);
        s->ix = nix;
        pthread_mutex_unlock(&s->ilock);
        s->end = at;
        s->last_off = last;
        s->dead = 0;
        s->saved_end = -1;
        final = NULL;
    } else {
        bs_osfile_fd_close(nw);
        ix_free(&nix);
        old = final; /* `old` owns it now; `final` must not be freed again below */
        final = NULL;
    }
    pthread_rwlock_unlock(&s->life);
    pthread_rwlock_rdlock(&s->life);
    bs_osfile_remove(old);
    free(old);
    free(final);
    free(tmp);
    if (!s->closed) {
        save_idx(s);
        BS_LOG_I("art", "art store: compacted the pack from %.1f to %.1f MB (%.1f MB dead) in %.0f ms",
                 before / 1048576.0, at / 1048576.0, dead / 1048576.0, (double)(bs_art_io_now() - t0) / 1e6);
    }
}

static void pk_idle(bs_art_backend *b)
{
    pk *s = (pk *)b;
    if (!begin_write(s))
        return;
    if (s->dead > bs_art_pack_compact_dead && s->dead * 4 > s->end) {
        compact(s);
    } else if (s->saved_end != s->end) {
        int err = save_idx(s);
        if (err)
            BS_LOG_W("art", "art store: couldn't save its index (%s)", strerror(err));
    }
    end_write(s);
}

static void pk_quarantine(bs_art_backend *b)
{
    pk *s = (pk *)b;
    pthread_rwlock_wrlock(&s->life);
    if (!s->closed) {
        s->closed = true;
        close_readers(s);
        bs_osfile_fd_close(s->w);
        s->w = NULL;
        set_aside(s);
    }
    pthread_rwlock_unlock(&s->life);
}

const bs_art_backend_ops bs_art_pack_ops = {
    .open = pk_open,
    .close = pk_close,
    .reader_open = pk_reader_open,
    .reader_close = pk_reader_close,
    .get = pk_get,
    .have = pk_have,
    .put = pk_put,
    .import = pk_import,
    .remove = pk_remove,
    .import_done = pk_import_done,
    .set_import_done = pk_set_import_done,
    .usage = pk_usage,
    .idle = pk_idle,
    .quarantine = pk_quarantine,
    .file_name = PACK_NAME,
};
