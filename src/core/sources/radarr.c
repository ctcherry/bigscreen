#include "core/sources/radarr.h"

bs_source_client bs_radarr_client(const bs_http_port *http, const bs_source_config *config)
{
    return (bs_source_client){
        .http = http,
        .kind = BS_RADARR,
        .name = "Radarr",
        .key = "radarr",
        .config = config,
        .api_root = "/api/v3",
    };
}

bool bs_radarr_system_status(const bs_source_client *radarr, bs_system_status *out, bs_source_reply *reply)
{
    return bs_source_system_status(radarr, out, reply);
}

bool bs_radarr_root_folders(const bs_source_client *radarr, bs_root_folders *out, bs_source_reply *reply)
{
    return bs_source_root_folders(radarr, out, reply);
}
