/*
 * The Sonarr adapter: a thin layer over the shared client (client.h) that
 * owns Sonarr's API version. Sonarr v4 speaks /api/v3; v5 adds /api/v5, so
 * when bigscreen follows it, only this adapter (its api_root and any
 * reshaped records) changes. Callers never build Sonarr URLs themselves.
 */
#ifndef BS_SOURCES_SONARR_H
#define BS_SOURCES_SONARR_H

#include "core/sources/client.h"

bs_source_client bs_sonarr_client(const bs_http_port *http, const bs_source_config *config);

bool bs_sonarr_system_status(const bs_source_client *sonarr, bs_system_status *out, bs_source_reply *reply);
bool bs_sonarr_root_folders(const bs_source_client *sonarr, bs_root_folders *out, bs_source_reply *reply);

#endif
