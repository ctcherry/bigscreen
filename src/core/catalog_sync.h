/*
 * Catalog Sync: brings the Catalog Store up to date from a Catalog Source
 * and records what bigscreen saw in the State Store (Arrival), committing
 * both in one transaction. Sources sync independently; a failed sync
 * leaves the last good copy untouched.
 *
 * So far: the light sync for Radarr (all Movies in one /movie call). The
 * Sonarr light sync, quick checks and full sweeps join this module with
 * their tickets.
 */
#ifndef BS_CATALOG_SYNC_H
#define BS_CATALOG_SYNC_H

#include <stdbool.h>
#include <stdint.h>

#include <sqlite3.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/util.h"

typedef struct bs_sync_result {
    bool ok;
    char *error;          /* one sentence when !ok */
    size_t title_count;   /* Titles the source reported */
    bs_ptr_list changed;  /* char * outside ids of new, changed and removed Titles */
} bs_sync_result;

void bs_sync_result_clear(bs_sync_result *result);

/* Light sync of Radarr's Movies. `db` is the catalog connection with
 * state.db attached (see bs_db_attach); `now_ms` is wall-clock time. */
void bs_sync_radarr_light(sqlite3 *db, const bs_http_port *http, const bs_source_config *radarr, int64_t now_ms,
                          bs_sync_result *out);

#endif
