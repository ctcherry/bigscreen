/*
 * The core's half of the Artwork Pipeline: what image handles mean, and
 * which art to ask the Artwork port for (ports.h) after a Catalog Sync.
 *
 * Handles are opaque outside this file and the platform's cache (which
 * names files after them). Each one changes whenever its image does:
 *   radarr:<radarrId>:<role>:<token>   a fetched Movie image; role is
 *                                      poster, fanart or clearlogo, token
 *                                      the lastWrite/h value from /movie.
 *   sonarr:<sonarrId>:<role>:<token>   the same for a Series, from /series.
 *   title:<outside id>:<hash>          a generated title card, used as the
 *                                      poster when the source has none; the
 *                                      hash covers the title and year.
 *
 * After each sync the core asks for every Library Title's art (posters
 * first, then fanart, then clearlogos, A–Z): Titles without a file get none
 * fetched (Episodes have no art). It forgets each handle that the catalog
 * had before the sync and hasn't after it, which is a removed Title or a
 * replaced image (wayfinder 08). The before and after sets cover the whole
 * catalog, Movies and Series, so one source's sync never forgets the
 * other's art. A Title that only lost its files keeps its art, so it isn't
 * fetched again when a file comes back.
 *
 * Once a run, after the first good sync of both sources, the port is told
 * to keep only the catalog's handles (bs_artwork_keep_catalog), which
 * sweeps what a forget missed (PL-8). Never with an empty or partly read
 * catalog: a source that failed has not had its good sync yet, and one
 * whose empty reply is held has not either.
 */
#ifndef BS_CORE_ARTWORK_H
#define BS_CORE_ARTWORK_H

#include <stdint.h>

#include <sqlite3.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/util.h"

/* malloc'd handles; see above. */
char *bs_artwork_radarr_handle(int64_t radarr_id, const char *role, const char *token);
char *bs_artwork_sonarr_handle(int64_t sonarr_id, const char *role, const char *token);
char *bs_artwork_title_card_handle(const char *key, const char *title, int year);

/* Every image handle the catalog's Movies and Series have now, in the
 * Library or not (char *, owned). false if either list couldn't be read
 * (*out then holds what could). */
bool bs_artwork_catalog_handles(sqlite3 *db, bs_ptr_list *out);
/* Asks the port for every Library Movie's art. No-op without a port. */
void bs_artwork_request_library(sqlite3 *db, const bs_source_config *radarr, const bs_artwork_port *port);
/* Asks the port for every Library Series' art, the same way. */
void bs_artwork_request_series(sqlite3 *db, const bs_source_config *sonarr, const bs_artwork_port *port);
/* Forgets each handle in `before` that isn't in `after`. */
void bs_artwork_forget_gone(const bs_ptr_list *before, const bs_ptr_list *after, const bs_artwork_port *port);
/* Tells the port to keep only the catalog's handles (keep_only). Nothing
 * when the port has no keep_only, the catalog can't be read whole, or it
 * names no handle at all. */
void bs_artwork_keep_catalog(sqlite3 *db, const bs_artwork_port *port);

#endif
