/*
 * The Catalog Sync runner: decides when each Catalog Source is checked
 * (quick check, light sync, full sweep), sends the requests through the
 * HTTP port, and applies the answers through catalog_sync.h. It knows
 * nothing of screens, Notices or playback: the core is told through the
 * callbacks. One check at a time per source.
 */
#ifndef BS_SYNC_RUNNER_H
#define BS_SYNC_RUNNER_H

#include <stdbool.h>
#include <stdint.h>

#include <sqlite3.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/sources/client.h"

typedef struct bs_sync_runner bs_sync_runner;

/* Calls into the core. All are made on the core's thread, from inside
 * bs_sync_runner_tick, _on_http, _refresh or _retry_first. `ctx` is passed
 * back as given. None may be NULL. */
typedef struct bs_sync_runner_callbacks {
    void *ctx;
    /* The first of `count` fresh, consecutive request ids. */
    uint64_t (*request_ids)(void *ctx, size_t count);
    /* A sync changed Titles in the stores: the core notifies
     * BS_CHANGE_TITLES and the screens that read them reload. */
    void (*data_changed)(void *ctx);
    /* A check started or ended, so bs_sync_runner_next_deadline_ms moved. */
    void (*schedule_changed)(void *ctx);
    /* A source failed a check (one sentence), or passed one. */
    void (*source_problem)(void *ctx, bs_source_kind kind, const char *reason);
    void (*source_recovered)(void *ctx, bs_source_kind kind);
    /* A Sonarr sync was stored, but the Episodes of `failed` Series
     * couldn't be fetched (`reason`: the first failure's sentence). The
     * sync time isn't recorded and the source isn't recovered: that waits
     * for a sync with no failed fetch. */
    void (*source_partial)(void *ctx, bs_source_kind kind, size_t failed, const char *reason);
    /* A source that had Titles reported none, and the reply is held
     * (catalog_sync.h): the library stays until it says so again. */
    void (*source_empty)(void *ctx, bs_source_kind kind);
    /* A sync of `kind` was stored. */
    void (*source_synced)(void *ctx, bs_source_kind kind);
    /* First launch: a source's first step came in or failed; ask
     * bs_sync_runner_status. */
    void (*first_step)(void *ctx);
} bs_sync_runner_callbacks;

/* `db` is the catalog connection with state.db attached. Works out each
 * source's first check (a full sweep if the last good one is older than
 * full_sweep_interval or unknown, else a light sync); they start at the
 * first tick. The callbacks are copied. */
bs_sync_runner *bs_sync_runner_new(sqlite3 *db, const bs_config *config, const bs_ports *ports,
                                   const bs_sync_runner_callbacks *callbacks);
/* Frees a sync in progress too. Late answers then match nothing. */
void bs_sync_runner_free(bs_sync_runner *runner);

/* Starts what is due on each idle source. `hold_syncs`: a film is on
 * screen, so no light sync or full sweep starts now; what is due stays due. */
void bs_sync_runner_tick(bs_sync_runner *runner, bool hold_syncs);
/* Clock monotonic ms of the next time tick has something to do (now, when
 * it already has), or -1. A sync that `hold_syncs` keeps back is not
 * counted, so a held sync never makes the loop spin. */
int64_t bs_sync_runner_next_deadline_ms(const bs_sync_runner *runner, bool hold_syncs);
/* An HTTP answer; true when it was one of the runner's requests. With
 * `hold_syncs` (as for tick) the sync it ends keeps its answers and
 * commits at the first tick without the hold; a Radarr answer is taken
 * whole (*response is left empty). */
bool bs_sync_runner_on_http(bs_sync_runner *runner, uint64_t id, bs_http_response *response, bool hold_syncs);
/* Refresh catalog: a full sweep of both sources now, or as soon as the
 * check each has in flight ends. */
void bs_sync_runner_refresh(bs_sync_runner *runner);

/* For the first launch's "Getting your library…" screen. */
typedef struct bs_sync_source_status {
    bool running;            /* a check of it is in flight */
    bool first_in;           /* Radarr's Movies / Sonarr's Series list are in */
    bool first_failed;       /* this attempt failed */
    const char *first_error; /* why; NULL = no reason kept. The runner's. */
} bs_sync_source_status;
bs_sync_source_status bs_sync_runner_status(const bs_sync_runner *runner, bs_source_kind kind);
/* The failed first launch's retry: a light sync of each source that is
 * idle and not in yet. */
void bs_sync_runner_retry_first(bs_sync_runner *runner);

#endif
