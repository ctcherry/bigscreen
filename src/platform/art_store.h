/*
 * The art store (ticket 37b): where the Artwork Pipeline's finished
 * variants are kept, behind one seam, so a one-file store can be tried
 * against today's one file per variant (Defender scans each file on its
 * first open on Windows; ticket 37's gap run).
 *
 * Backends, chosen once at start by BIGSCREEN_EXP_ART_STORE:
 *
 *   files   today's <art_dir>/<key>.<variant suffix> files (the default on
 *           every OS)
 *   sqlite  art.v1.db in the cache folder: one row per variant, read with
 *           sqlite3_blob_read (art_store_sqlite.c)
 *   pack    art.v1.pack in the cache folder: append-only records, an
 *           index in memory saved as art.v1.idx, positional reads
 *           (art_store_pack.c)
 *
 * During the trial the files stay the source of truth: with a one-file
 * store every put and remove also goes to the files, a store miss reads
 * the file and imports its bytes on the store's own thread, and the first
 * launch with the store imports every file in the art folder. Turning the
 * flag off, or running an older build, just works. A corrupt store
 * (SQLITE_CORRUPT or SQLITE_NOTADB; a pack with a bad header) is renamed to <name>.bad and the
 * files serve the rest of the run; the next launch imports again.
 *
 * Keys are the file name's stem, "<safe>-<fnv64>" (bs_art_key), so the
 * bulk import is a plain walk of the art folder. A handle changes
 * whenever its image does, so an entry is written once and never updated.
 *
 * Thread-safe. Each loader thread opens its own reader; the rest
 * (the pipeline's workers) share the store's writer.
 */
#ifndef BS_PLATFORM_ART_STORE_H
#define BS_PLATFORM_ART_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/artwork.h"

typedef enum bs_art_store_kind {
    BS_ART_STORE_FILES,
    BS_ART_STORE_SQLITE,
    BS_ART_STORE_PACK,
    BS_ART_STORE_KINDS
} bs_art_store_kind;

extern const char *const bs_art_store_names[BS_ART_STORE_KINDS]; /* "files", "sqlite", "pack" */

/* BIGSCREEN_EXP_ART_STORE's value: NULL or "" is files. false (and files)
 * for anything else unknown. */
bool bs_art_store_parse(const char *value, bs_art_store_kind *out);

/* ---- Keys and file names ---------------------------------------------------- */

#define BS_ART_KEY_MAX 128

/* A handle's key: the handle made safe for a file name (at most 95
 * characters of [A-Za-z0-9-], the rest '_'), '-', and its 64-bit FNV-1a
 * hash in hex. */
void bs_art_key(const char *handle, char key[BS_ART_KEY_MAX]);
/* "card.jpg", "backdrop.jpg", "logo.png", "card2.jpg". */
const char *bs_art_variant_suffix(bs_art_variant v);
/* <art_dir>/<key>.<suffix>, malloc'd. */
char *bs_art_key_path(const char *art_dir, const char *key, bs_art_variant v);
/* A file name in the art folder back to its key and variant; false for
 * anything else (temporary files, the store's own files). */
bool bs_art_parse_name(const char *name, char key[BS_ART_KEY_MAX], bs_art_variant *v);

/* ---- The store -------------------------------------------------------------- */

typedef struct bs_art_store bs_art_store;
typedef struct bs_art_store_reader bs_art_store_reader;

typedef struct bs_art_store_options {
    const char *art_dir;   /* the files; created if missing */
    const char *store_dir; /* where art.v1.db or art.v1.pack goes (the cache folder); NULL = art_dir */
    bs_art_store_kind kind;
    /* Imports (a miss's file, and every file at the first launch) on the
     * store's thread. Tests may turn it off and call bs_art_store_import_now. */
    bool no_import_thread;
} bs_art_store_options;

/* Never NULL: a store that can't be opened is logged and the files serve
 * (bs_art_store_kind_of says files). */
bs_art_store *bs_art_store_open(const bs_art_store_options *options);
/* Stops the import (a bulk import left half done carries on next launch),
 * closes every reader still open and the store, and logs its counts. */
void bs_art_store_close(bs_art_store *s);

/* What serves now: files after a fallback, or when the flag asked for a
 * backend this build doesn't have. */
bs_art_store_kind bs_art_store_kind_of(bs_art_store *s);
const char *bs_art_store_art_dir(const bs_art_store *s);

/* One per thread that reads (the texture loaders). Never NULL. */
bs_art_store_reader *bs_art_store_reader_open(bs_art_store *s);
void bs_art_store_reader_close(bs_art_store_reader *r);

/* A variant's bytes, in one malloc'd buffer (free it; the files backend's
 * may be larger than *len). `r` may be NULL (the writer's connection,
 * under its lock). With `ns` (BS_ART_IO_STAGES of them, art_io.h), the
 * lookup is added to ns[BS_ART_IO_OPEN], the read to [READ] and the
 * release to [CLOSE]; a miss that reads the file adds the file's open,
 * read and close too. 0, ENOENT when there is none, else an errno. */
int bs_art_store_get(bs_art_store *s, bs_art_store_reader *r, const char *key, bs_art_variant v, unsigned char **data,
                     size_t *len, uint64_t *ns);
/* The pipeline's cache check: whether each variant is there (a file of
 * more than 0 bytes; a one-file store's entry, from its index alone, in one
 * lookup for the key). With a one-file store, a variant it lacks is looked
 * for in the files, and imported when found. */
void bs_art_store_have(bs_art_store *s, const char *key, const bs_art_variant *v, int n, bool *have);
/* Stores a variant (w x h pixels, for the store's row). The file is
 * written first; false + *error (malloc'd) if that fails. A one-file
 * store's failure is logged, not returned. */
bool bs_art_store_put(bs_art_store *s, const char *key, bs_art_variant v, const unsigned char *data, size_t len, int w,
                      int h, char **error);
/* Deletes a variant: the file's errno (0, or ENOENT when there was none). */
int bs_art_store_remove(bs_art_store *s, const char *key, bs_art_variant v);
/* The art folder's files and bytes (bs_osfile_dir_usage). */
int bs_art_store_usage(bs_art_store *s, size_t *files, long long *bytes);
/* After a burst of work: the store's own log line and upkeep (SQLite's
 * incremental vacuum once its free pages pass 32 MB). */
void bs_art_store_idle(bs_art_store *s);

/* ---- Import and counts ------------------------------------------------------ */

/* Runs the bulk import (if the store has never finished one) and the
 * queued imports on the calling thread, to the end. For tests. */
void bs_art_store_import_now(bs_art_store *s);
/* Blocks until the store's thread has nothing left to import. For tests
 * and headless runs. */
void bs_art_store_wait_import(bs_art_store *s);

typedef struct bs_art_store_stats {
    bs_art_store_kind asked, kind; /* the flag's, and what serves now */
    double open_ms;   /* the store's first open (Defender's scan of it included); -1 = none */
    double index_ms;  /* its first queries (SQLite: the schema and the import marker); -1 = none */
    double import_ms; /* the bulk import's wall time; -1 = none ran this launch */
    bool import_done; /* the store has every file (a bulk import has finished, now or before) */
    size_t imported;  /* variants imported this launch (bulk and misses) */
    size_t hits, misses; /* gets the store answered, gets read from the files */
    bool fell_back;   /* a corrupt store went to the files */
} bs_art_store_stats;

void bs_art_store_read_stats(bs_art_store *s, bs_art_store_stats *out);
/* The same for the store open now (the one the binary made), for --bench.
 * false if none is open. */
bool bs_art_store_read_current(bs_art_store_stats *out);

#endif
