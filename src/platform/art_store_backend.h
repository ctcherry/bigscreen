/*
 * Inside the art store (art_store.h): the files, which are always there
 * (the source of truth during the trial), and the one-file backends
 * (sqlite and pack) behind one table of functions. art_store.c
 * holds the policy (dual writes, a miss's file and its import, the bulk
 * import, falling back to the files); a backend only keeps bytes.
 */
#ifndef BS_PLATFORM_ART_STORE_BACKEND_H
#define BS_PLATFORM_ART_STORE_BACKEND_H

#include "platform/art_store.h"

/* ---- The files (art_store_files.c) ------------------------------------------ */

/* The variant's file read to the end, timed into ns (open, read, close) as
 * the texture loader's own reads were before the store. 0, or an errno (ENOENT: no file). */
int bs_art_files_get(const char *art_dir, const char *key, bs_art_variant v, unsigned char **data, size_t *len,
                     uint64_t *ns);
/* 0 and the size, or an errno. */
int bs_art_files_size(const char *art_dir, const char *key, bs_art_variant v, long long *size);
bool bs_art_files_put(const char *art_dir, const char *key, bs_art_variant v, const unsigned char *data, size_t len,
                      char **error);
int bs_art_files_remove(const char *art_dir, const char *key, bs_art_variant v);

/* ---- A one-file backend ----------------------------------------------------- */

typedef enum bs_art_rc {
    BS_ART_OK,
    BS_ART_MISS,   /* not in the store */
    BS_ART_FAIL,   /* an error that leaves the store usable (busy, full disk) */
    BS_ART_BROKEN, /* corrupt or not a store: the files serve from now on */
} bs_art_rc;

/* One variant for a batch import. */
typedef struct bs_art_item {
    char key[BS_ART_KEY_MAX];
    bs_art_variant v;
    unsigned char *data;
    size_t len;
    int w, h;
} bs_art_item;

typedef struct bs_art_backend bs_art_backend;

typedef struct bs_art_backend_ops {
    /* Opens or creates the store in `dir`. NULL + *broken when the store
     * there is corrupt (the backend has renamed it to .bad already); NULL
     * and !*broken for any other failure (logged). open_ms and index_ms as
     * bs_art_store_stats says. */
    bs_art_backend *(*open)(const char *dir, bool *broken, double *open_ms, double *index_ms);
    /* After quarantine too: frees everything. */
    void (*close)(bs_art_backend *b);
    /* A reader for one thread; NULL if it can't open one (gets then use
     * the shared connection). */
    void *(*reader_open)(bs_art_backend *b);
    void (*reader_close)(bs_art_backend *b, void *reader);
    /* As bs_art_store_get, into an exact-size buffer. reader NULL = the
     * shared connection. */
    bs_art_rc (*get)(bs_art_backend *b, void *reader, const char *key, bs_art_variant v, unsigned char **data,
                     size_t *len, uint64_t *ns);
    /* Which of a key's variants it has, from the index alone (with 64 KiB
     * pages a row's first page is most of its image: never read it to
     * check). */
    bs_art_rc (*have)(bs_art_backend *b, const char *key, bool have[BS_ART_VARIANT_COUNT]);
    /* Writes (or replaces) one variant. */
    bs_art_rc (*put)(bs_art_backend *b, const char *key, bs_art_variant v, const unsigned char *data, size_t len, int w,
                     int h);
    /* Adds those it lacks, in one transaction; *added how many were new. */
    bs_art_rc (*import)(bs_art_backend *b, const bs_art_item *items, size_t n, size_t *added);
    bs_art_rc (*remove)(bs_art_backend *b, const char *key, bs_art_variant v);
    /* The marker that a bulk import has finished. */
    bool (*import_done)(bs_art_backend *b);
    bs_art_rc (*set_import_done)(bs_art_backend *b);
    /* Entries (from the index) and the store's file size, for the log. */
    bs_art_rc (*usage)(bs_art_backend *b, size_t *entries, long long *file_bytes);
    /* Upkeep after a burst of work (may do nothing). */
    void (*idle)(bs_art_backend *b);
    /* After BS_ART_BROKEN: waits for calls in progress, closes every
     * connection (readers' too) and renames the store to .bad. Later calls
     * return BS_ART_BROKEN. Once only (the caller makes sure). */
    void (*quarantine)(bs_art_backend *b);
    const char *file_name; /* "art.v1.db", for the log */
} bs_art_backend_ops;

struct bs_art_backend {
    const bs_art_backend_ops *ops;
};

extern const bs_art_backend_ops bs_art_sqlite_ops;
extern const bs_art_backend_ops bs_art_pack_ops; /* art_store_pack.c */
/* The pack compacts at idle once its dead bytes pass this (32 MB) and a
 * quarter of the pack. Tests lower it. */
extern long long bs_art_pack_compact_dead;
/* Tests only: called where compaction has let go of the store's lock and not
 * yet taken it again for the swap, so a test can close the store there. */
extern void (*bs_art_pack_compact_swap_hook)(void);

#endif
