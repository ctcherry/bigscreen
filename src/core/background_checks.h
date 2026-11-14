/*
 * The non-blocking startup checks, run in the background after the first
 * screen is up (spec, Contracts -> Startup checks): for each Catalog Source,
 * the same steps `bigscreen --check` runs (check_steps.h):
 *   1. /system/status answers with its key, and is the right app;
 *   2. every root folder it lists has a [[path_map]] rule;
 *   3. one sample file per root folder exists and is readable after
 *      rewriting.
 * Any failure raises a Notice (core/notices.h); nothing here stops
 * browsing. This is the app's driver of those steps; `--check` has the
 * blocking one (source_checks.c). Each finding carries its Notice sentence,
 * so the two say the same thing in the same words.
 *
 * HTTP goes through the port's `start` (answers: bs_core_on_http_response
 * -> bs_bg_checks_on_http) and the sample-file probe through the fs port's
 * `probe_start` (answers: bs_core_on_fs_result -> bs_bg_checks_on_fs), whose
 * answer says whether the share is up too (bs_fs_probe_classify, the same
 * ladder as Play's start check), so the share is never asked synchronously
 * and the window never waits on a Catalog Source or a hung Media Share.
 * Without an asynchronous `start` no check is made. Each source's sample
 * files come from the catalog its first good sync of the run stored
 * (bs_bg_checks_on_synced): Radarr's Movie files, and Sonarr's
 * lowest-numbered Episode file of each Series, so /movie and /series are
 * not fetched twice. A source with no good sync in the run has no sample
 * checked (its own Notice is up).
 *
 * Notice keys: "source:<sonarr|radarr>" (also used by a failed or partial sync),
 * "rootfolders:<source>", "pathmap:<source>:<folder or file>",
 * "sample:<source>:<folder>", and "media-share" (the Media Share isn't
 * available; ticket 21's Play probe raises and clears the same key, with
 * the same sentence: bs_fs_share_down_sentence).
 */
#ifndef BS_BACKGROUND_CHECKS_H
#define BS_BACKGROUND_CHECKS_H

#include <stdbool.h>
#include <stdint.h>

#include "core/ports.h"
#include "core/sources/client.h"

typedef struct bs_core bs_core;
typedef struct bs_bg_checks bs_bg_checks;

/* A Catalog Source can't be used (a failed sync or a failed check): raises
 * its one Notice, "source:<key>", unless it is already up. With a last good
 * sync on record the sentence is "Can't reach Radarr. Showing your library
 * as of 2 hours ago. <reason>", else just the reason. */
void bs_core_source_problem(bs_core *core, bs_source_kind kind, const char *reason);
/* A source that had Titles reported none, and the reply is held
 * (catalog_sync.h): the same Notice, unless it is already up, saying so:
 * "Radarr says it has no Movies. Showing your library as of 2 hours ago.
 * If it says the same at the next check, bigscreen will show none." */
void bs_core_source_empty(bs_core *core, bs_source_kind kind);
/* A Sonarr sync was stored, but the Episodes of `failed` Series couldn't
 * be fetched: the same Notice, unless it is already up: "Can't get the
 * Episodes of 2 Series from Sonarr. Showing your library as of 2 hours
 * ago. <reason>", or without a last whole sync on record "Can't get the
 * Episodes of 2 Series from Sonarr. <reason>". It clears at the first sync
 * with no failed fetch (code review KD-05). */
void bs_core_source_partial(bs_core *core, bs_source_kind kind, size_t failed, const char *reason);
/* A sync worked: that Notice clears. */
void bs_core_source_recovered(bs_core *core, bs_source_kind kind);

bs_bg_checks *bs_bg_checks_new(void);
void bs_bg_checks_free(bs_bg_checks *checks);

/* Starts the checks for both sources (once; later calls do nothing). */
void bs_bg_checks_start(bs_core *core, bs_bg_checks *checks);
/* Routes an answer; true when it was the checks' own. */
bool bs_bg_checks_on_http(bs_core *core, bs_bg_checks *checks, uint64_t id, bs_http_response *response);
bool bs_bg_checks_on_fs(bs_core *core, bs_bg_checks *checks, uint64_t id, const bs_fs_probe_result *result);
/* A sync of `kind` stored the catalog: its sample files can be picked. */
void bs_bg_checks_on_synced(bs_core *core, bs_bg_checks *checks, bs_source_kind kind);

#endif
