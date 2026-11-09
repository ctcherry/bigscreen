/*
 * The core's half of the Artwork Pipeline: what image handles mean, and
 * which art to ask the Artwork port for (ports.h) after a Catalog Sync.
 *
 * Handles are opaque outside this file and the platform's cache (which
 * names files after them). Each one changes whenever its image does:
 *   radarr:<radarrId>:<role>:<token>   a fetched image; role is poster,
 *                                      fanart or clearlogo, token the
 *                                      lastWrite/h value from /movie.
 *   title:<outside id>:<hash>          a generated title card, used as the
 *                                      poster when Radarr has none; the hash
 *                                      covers the title and year.
 *
 * After each sync the core asks for every Library Title's art (posters
 * first, then fanart, then clearlogos, A–Z): Titles without a file get none
 * fetched. It forgets each handle that the catalog had before the sync and
 * hasn't after it, which is a removed Title or a replaced image (wayfinder
 * 08). A Movie that only lost its file keeps its art, so it isn't fetched
 * again when the file comes back.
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
char *bs_artwork_title_card_handle(const char *key, const char *title, int year);

/* Every image handle the catalog's Movies have now, with or without a file
 * (char *, owned). */
void bs_artwork_catalog_handles(sqlite3 *db, bs_ptr_list *out);
/* Asks the port for every Library Movie's art. No-op without a port. */
void bs_artwork_request_library(sqlite3 *db, const bs_source_config *radarr, const bs_artwork_port *port);
/* Forgets each handle in `before` that isn't in `after`. */
void bs_artwork_forget_gone(const bs_ptr_list *before, const bs_ptr_list *after, const bs_artwork_port *port);

#endif
