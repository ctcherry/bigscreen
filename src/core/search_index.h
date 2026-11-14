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

typedef struct bs_search_builder bs_search_builder;
bs_search_builder *bs_search_builder_new(void);
/* Reads up to `max_titles` more Titles (Movies, then Series) through Library
 * Rules' lean Title reads. True while there is more to read. */
bool bs_search_builder_step(bs_search_builder *builder, sqlite3 *db, int max_titles);
/* Whether a read failed, so the index is partial. Call when step returned false. */
bool bs_search_builder_failed(const bs_search_builder *builder);
/* The finished index; frees the builder. Call when step returned false. */
bs_search_index *bs_search_builder_finish(bs_search_builder *builder);
void bs_search_builder_free(bs_search_builder *builder); /* abandon */

/* New, step until done, finish. Never NULL; partial on failure. */
bs_search_index *bs_search_index_build(sqlite3 *db);
/* The index is counted: retain adds a reference, free drops one. */
bs_search_index *bs_search_index_retain(bs_search_index *index);
void bs_search_index_free(bs_search_index *index);
size_t bs_search_index_title_count(const bs_search_index *index);

/* The Titles matching `query` (UTF-8), best first. An empty query (or one
 * with nothing but punctuation) matches nothing. */
void bs_search_index_query(const bs_search_index *index, const char *query, bs_search_hits *out);
void bs_search_hits_clear(bs_search_hits *hits);

/* The normal form of `text` for matching: lower-case words separated by one
 * space, punctuation inside a word removed. malloc'd. */
char *bs_search_normalise(const char *text);
/* Always the utf8proc path, so a test can compare the fast path with it. */
char *bs_search_normalise_reference(const char *text);

#endif
