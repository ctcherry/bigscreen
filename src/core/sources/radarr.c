#include "core/sources/radarr.h"

#include <stdlib.h>

#include "core/log.h"
#include "core/tunables.h"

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

bool bs_radarr_movies(const bs_source_client *radarr, bs_movie_list *out, bs_source_reply *reply)
{
    static const char path[] = "/movie";
    *out = (bs_movie_list){0};
    if (!bs_source_get_timeout(radarr, path, BS_HTTP_CATALOG_TIMEOUT_MS, reply))
        return false;
    char *error = NULL;
    bool ok = bs_radarr_parse_movies(reply->body, reply->body_len, out, &error);
    if (!ok) {
        BS_LOG_W("radarr", "%s", error);
        free(error);
        bs_source_reply_bad(radarr, path, reply);
        return false;
    }
    free(reply->body);
    reply->body = NULL;
    reply->body_len = 0;
    return true;
}
