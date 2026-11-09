/*
 * The Search Index (spec, Module breakdown 9): every Title in the Library
 * (a Movie with a file, a Series with at least one Episode file) by its
 * main, alternate and original titles, in memory.
 *
 * Normalising (bs_search_normalise): case-folded, accents stripped, "&" is
 * the word "and", and punctuation inside a word vanishes ("Spider-Man" is
 * "spiderman") while elsewhere it separates words. A name is indexed both
 * ways ("spiderman" and "spider man"), so either typing finds it.
 *
 * Matching: every query word must be the start of some word of one of the
 * Title's names. Ranking: a name that starts with the whole query first,
 * then word matches, then sort title A-Z. No typo tolerance.
 *
 * The index is a snapshot; build a new one when the catalog changes.
 */
#ifndef BS_CORE_SEARCH_INDEX_H
#define BS_CORE_SEARCH_INDEX_H

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct bs_search_index bs_search_index;

/* One Title found. The strings belong to the index and live until it is
 * freed. */
typedef struct bs_search_hit {
    bool is_series;
    const char *key; /* outside id */
    const char *title;
    int year;           /* 0 = unknown */
    const char *poster; /* image handles, as in Library Rules */
    const char *fanart; /* NULL = none */
    const char *clearlogo;
} bs_search_hit;

typedef struct bs_search_hits {
    bs_search_hit *items; /* best first */
    size_t count;
} bs_search_hits;

/* Reads the Library through Library Rules (membership, posters) plus the
 * catalog's original and alternate titles. Never NULL; empty on failure. */
bs_search_index *bs_search_index_build(sqlite3 *db);
void bs_search_index_free(bs_search_index *index);
size_t bs_search_index_title_count(const bs_search_index *index);

/* The Titles matching `query` (UTF-8), best first. An empty query (or one
 * with nothing but punctuation) matches nothing. */
void bs_search_index_query(const bs_search_index *index, const char *query, bs_search_hits *out);
void bs_search_hits_clear(bs_search_hits *hits);

/* The normal form of `text` for matching: lower-case words separated by one
 * space, punctuation inside a word removed. malloc'd. */
char *bs_search_normalise(const char *text);

#endif
