#include "core/sources/sonarr.h"

bs_source_client bs_sonarr_client(const bs_http_port *http, const bs_source_config *config)
{
    return (bs_source_client){
        .http = http,
        .kind = BS_SONARR,
        .name = "Sonarr",
        .key = "sonarr",
        .config = config,
        .api_root = "/api/v3",
    };
}

bool bs_sonarr_system_status(const bs_source_client *sonarr, bs_system_status *out, bs_source_reply *reply)
{
    return bs_source_system_status(sonarr, out, reply);
}

bool bs_sonarr_root_folders(const bs_source_client *sonarr, bs_root_folders *out, bs_source_reply *reply)
{
    return bs_source_root_folders(sonarr, out, reply);
}
