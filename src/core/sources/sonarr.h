/*
 * The Sonarr adapter: a thin layer over the shared client (client.h) that
 * owns Sonarr's API version. Sonarr v4 speaks /api/v3; v5 adds /api/v5, so
 * when bigscreen follows it, only this adapter (its api_root and any
 * reshaped records) changes. Callers never build Sonarr URLs themselves.
 */
#ifndef BS_SOURCES_SONARR_H
#define BS_SOURCES_SONARR_H

#include "core/sources/client.h"
#include "core/sources/sonarr_series.h"

bs_source_client bs_sonarr_client(const bs_http_port *http, const bs_source_config *config);

bool bs_sonarr_system_status(const bs_source_client *sonarr, bs_system_status *out, bs_source_reply *reply);
bool bs_sonarr_root_folders(const bs_source_client *sonarr, bs_root_folders *out, bs_source_reply *reply);

/* The light sync's two kinds of request, asynchronously: the URL to start
 * (malloc'd, fetched with BS_HTTP_CATALOG_TIMEOUT_MS), then its answer
 * parsed. On failure `reply` holds the sentence and *out is left empty.
 *   GET /series                                       every Series
 *   GET /episode?seriesId=N&includeEpisodeFile=true   one Series' Episodes */
char *bs_sonarr_series_url(const bs_source_client *sonarr);
bool bs_sonarr_series_from_response(const bs_source_client *sonarr, bs_http_response *response, bs_series_list *out,
                                    bs_source_reply *reply);
char *bs_sonarr_episodes_url(const bs_source_client *sonarr, int64_t series_id);
bool bs_sonarr_episodes_from_response(const bs_source_client *sonarr, int64_t series_id, const char *series_key,
                                      bs_http_response *response, bs_episode_list *out, bs_source_reply *reply);
/* An original image through /api/v3/mediacover (which takes the API key).
 * `role` is "poster", "fanart" or "clearlogo". malloc'd. */
char *bs_sonarr_mediacover_url(const bs_source_client *sonarr, int64_t series_id, const char *role);

#endif
