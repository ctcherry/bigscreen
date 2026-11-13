/*
 * Which saved GL programs to delete (ticket 27). gfx.c saves each linked
 * program as <cache>/gl/<set>-<key>.bin: <set> hashes GL_VENDOR,
 * GL_RENDERER, GL_VERSION and this build's program sources, <key> one
 * program's two sources. A new driver, another GPU or a build with other
 * sources makes a new <set>, and the old files would never be loaded
 * again. Pure, so tests/ui/ can check it.
 */
#ifndef BS_PROGRAM_CACHE_RULES_H
#define BS_PROGRAM_CACHE_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* More current files than this and the oldest go: a build links 2 fixed
 * programs and up to 24 base-pass ones (gfx.c's BASE_PROGS). */
#define BS_PROGRAM_CACHE_CAP 32

typedef struct bs_program_file {
    const char *name;
    int64_t mtime; /* comparable between files of one listing */
} bs_program_file;

/* FNV-1a of `s` (NULL as "") into h, then a separator byte, so that
 * ("ab", "c") and ("a", "bc") differ: the set's and a program's key's
 * hash. */
uint64_t bs_program_hash(uint64_t h, const char *s);

/* The file name for a program (buf at least 38 bytes). */
void bs_program_file_name(uint64_t set, uint64_t key, char *buf, size_t size);

/* Marks remove[i] for every ".bin" file that isn't "<set>-<16 hex>.bin" for
 * this set (another driver or sources, or the older "<key>.bin" names),
 * and for the current set's files beyond the newest `cap`. Other files are
 * left alone. Returns how many are marked. */
size_t bs_program_cache_stale(const bs_program_file *files, size_t n, uint64_t set, size_t cap, bool *remove);

#endif
