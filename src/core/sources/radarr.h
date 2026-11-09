/*
 * The Radarr adapter over the shared client (client.h): /api/v3.
 * Callers never build Radarr URLs themselves.
 */
#ifndef BS_SOURCES_RADARR_H
#define BS_SOURCES_RADARR_H

#include "core/sources/client.h"

bs_source_client bs_radarr_client(const bs_http_port *http, const bs_source_config *config);

bool bs_radarr_system_status(const bs_source_client *radarr, bs_system_status *out, bs_source_reply *reply);
bool bs_radarr_root_folders(const bs_source_client *radarr, bs_root_folders *out, bs_source_reply *reply);

#endif
