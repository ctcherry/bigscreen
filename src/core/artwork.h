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
 * Art is kept for Library Titles: after each sync the core asks for every
 * Library Title's art (posters first, then fanart, then clearlogos, A–Z),
 * and forgets each handle that was in the Library before the sync and
 * isn't after it (a removed Title, a replaced image, a lost file).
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

/* Every image handle the Library's Movies have now (char *, owned). */
void bs_artwork_library_handles(sqlite3 *db, bs_ptr_list *out);
/* Asks the port for every Library Movie's art. No-op without a port. */
void bs_artwork_request_library(sqlite3 *db, const bs_source_config *radarr, const bs_artwork_port *port);
/* Forgets each handle in `before` that isn't in `after`. */
void bs_artwork_forget_gone(const bs_ptr_list *before, const bs_ptr_list *after, const bs_artwork_port *port);

#endif
