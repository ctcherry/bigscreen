/*
 * Catalog Source client: the shared GET helper under the Sonarr and Radarr
 * adapters (sonarr.h, radarr.h).
 *
 * Every request is a GET (ADR 0002) to <url><api_root><path>, with the API
 * key in the X-Api-Key header and never in the query string, and a timeout
 * of BS_HTTP_TIMEOUT_MS unless the caller picks another. Failures come back as one plain sentence naming
 * the source, its URL and the config key to fix (wrong key, unreachable,
 * timeout, other HTTP status, or a reply that isn't the JSON expected).
 */
#ifndef BS_SOURCES_CLIENT_H
#define BS_SOURCES_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/config.h"
#include "core/ports.h"

typedef enum bs_source_kind {
    BS_SONARR,
    BS_RADARR,
} bs_source_kind;

/* "sonarr" / "radarr" (config sections, store keys, Notice keys) and
 * "Sonarr" / "Radarr" (for sentences). */
const char *bs_source_key(bs_source_kind kind);
const char *bs_source_name(bs_source_kind kind);

typedef struct bs_source_client {
    const bs_http_port *http;
    bs_source_kind kind;
    const char *name;     /* "Sonarr" / "Radarr", for sentences */
    const char *key;      /* "sonarr" / "radarr", the config section */
    const bs_source_config *config;
    const char *api_root; /* "/api/v3"; Sonarr's adapter may pick "/api/v5" later */
} bs_source_client;

typedef enum bs_source_error {
    BS_SOURCE_OK,
    BS_SOURCE_WRONG_KEY,   /* 401 / 403 */
    BS_SOURCE_UNREACHABLE, /* refused, DNS, no route */
    BS_SOURCE_TIMEOUT,
    BS_SOURCE_HTTP_STATUS, /* any other non-2xx */
    BS_SOURCE_BAD_REPLY,   /* not the JSON shape expected */
    BS_SOURCE_FAILED,      /* other transport failure */
} bs_source_error;

typedef struct bs_source_reply {
    bs_source_error error;
    long status;   /* HTTP status, 0 when there was no response */
    char *body;    /* raw JSON on success (owned) */
    size_t body_len;
    char *message; /* one sentence when error != OK (owned) */
} bs_source_reply;

/* GETs <url><api_root><path>; path starts with '/' and may carry a query.
 * Returns true on a 2xx answer. Uses BS_HTTP_TIMEOUT_MS. */
bool bs_source_get(const bs_source_client *client, const char *path, bs_source_reply *out);
/* The same with its own timeout, for whole-catalog fetches such as /movie
 * (BS_HTTP_CATALOG_TIMEOUT_MS). */
bool bs_source_get_timeout(const bs_source_client *client, const char *path, int timeout_ms, bs_source_reply *out);
/* The asynchronous form, in two halves: the URL to start (malloc'd), then
 * the answer turned into a reply exactly as bs_source_get_timeout would
 * (taking the response's body on success). */
char *bs_source_url(const bs_source_client *client, const char *path);
bool bs_source_reply_from_response(const bs_source_client *client, const char *path, int timeout_ms,
                                   bs_http_response *response, bs_source_reply *out);
/* Marks a reply as BAD_REPLY (after a parse failure) with its sentence. */
void bs_source_reply_bad(const bs_source_client *client, const char *path, bs_source_reply *reply);
void bs_source_reply_clear(bs_source_reply *reply);

/* ---- Records shared by both sources ------------------------------------- */

typedef struct bs_system_status {
    char *app_name; /* "Sonarr", "Radarr" */
    char *version;
    char *raw_json;
} bs_system_status;

typedef struct bs_root_folder {
    char *path; /* as the Catalog Source reports it */
    bool accessible;
} bs_root_folder;

typedef struct bs_root_folders {
    bs_root_folder *items;
    size_t count;
    char *raw_json;
} bs_root_folders;

/* GET /system/status and /rootfolder, parsed. On failure `reply` holds the
 * sentence and the record is left empty. On success `reply` keeps the
 * status and the record owns the raw JSON. */
bool bs_source_system_status(const bs_source_client *client, bs_system_status *out, bs_source_reply *reply);
bool bs_source_root_folders(const bs_source_client *client, bs_root_folders *out, bs_source_reply *reply);
/* The parsing halves of the two above, for an asynchronous caller that has
 * the answer already (bs_source_reply_from_response) for these paths. The
 * reply must be a good answer; a body that isn't the JSON expected turns it
 * into BS_SOURCE_BAD_REPLY. */
extern const char bs_path_system_status[];
extern const char bs_path_root_folders[];
bool bs_source_system_status_parse(const bs_source_client *client, bs_system_status *out, bs_source_reply *reply);
bool bs_source_root_folders_parse(const bs_source_client *client, bs_root_folders *out, bs_source_reply *reply);
/* The quick check (ticket 17), the same on both sources, asynchronously:
 *   GET /history/since?date=<ISO 8601>
 * The URL to start (malloc'd, fetched with BS_HTTP_TIMEOUT_MS), then its
 * answer parsed: *found is how many records may have changed the catalog
 * (imports, deletions, renames; not grabs or failed/ignored downloads,
 * which leave the files as they were), not counting a record dated at or
 * before `seen_ms` (the newest date an earlier answer had; -1 for none).
 * *newest_ms is the newest `date` in the answer, on the source's clock, -1
 * when no record has one. When `series_ids` isn't NULL, the `seriesId`
 * (above 0) of each record counted is added to it, once each (Sonarr's
 * history names the Series a record is about; a record without one names
 * nothing). False with the sentence in `reply` when the fetch failed or the
 * answer isn't a JSON array. */
typedef struct bs_id_list {
    int64_t *items;
    size_t count;
} bs_id_list;
void bs_id_list_clear(bs_id_list *list);

char *bs_source_history_url(const bs_source_client *client, int64_t since_ms);
bool bs_source_history_from_response(const bs_source_client *client, bs_http_response *response, int64_t seen_ms,
                                     size_t *found, int64_t *newest_ms, bs_id_list *series_ids,
                                     bs_source_reply *reply);

void bs_system_status_clear(bs_system_status *status);
void bs_root_folders_clear(bs_root_folders *folders);

#endif
