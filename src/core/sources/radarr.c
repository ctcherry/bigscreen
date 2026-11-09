#include "core/sources/radarr.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/tunables.h"
#include "core/util.h"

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

static const char movies_path[] = "/movie";

char *bs_radarr_movies_url(const bs_source_client *radarr) { return bs_source_url(radarr, movies_path); }

static bool parse_movies(const bs_source_client *radarr, bs_movie_list *out, bs_source_reply *reply)
{
    char *error = NULL;
    bool ok = bs_radarr_parse_movies(reply->body, reply->body_len, out, &error);
    if (!ok) {
        BS_LOG_W("radarr", "%s", error);
        free(error);
        bs_source_reply_bad(radarr, movies_path, reply);
        return false;
    }
    free(reply->body);
    reply->body = NULL;
    reply->body_len = 0;
    return true;
}

bool bs_radarr_movies(const bs_source_client *radarr, bs_movie_list *out, bs_source_reply *reply)
{
    *out = (bs_movie_list){0};
    if (!bs_source_get_timeout(radarr, movies_path, BS_HTTP_CATALOG_TIMEOUT_MS, reply))
        return false;
    return parse_movies(radarr, out, reply);
}

bool bs_radarr_movies_from_response(const bs_source_client *radarr, bs_http_response *response, bs_movie_list *out,
                                    bs_source_reply *reply)
{
    *out = (bs_movie_list){0};
    if (!bs_source_reply_from_response(radarr, movies_path, BS_HTTP_CATALOG_TIMEOUT_MS, response, reply))
        return false;
    return parse_movies(radarr, out, reply);
}

char *bs_radarr_mediacover_url(const bs_source_client *radarr, int64_t radarr_id, const char *role)
{
    /* Radarr stores clearlogos as PNG and every other cover as JPEG. */
    const char *ext = strcmp(role, "clearlogo") == 0 ? "png" : "jpg";
    char *path = bs_xasprintf("/mediacover/%lld/%s.%s", (long long)radarr_id, role, ext);
    char *url = bs_source_url(radarr, path);
    free(path);
    return url;
}
