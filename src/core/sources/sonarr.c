#include "core/sources/sonarr.h"

#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/tunables.h"
#include "core/util.h"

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

static const char series_path[] = "/series";

char *bs_sonarr_series_url(const bs_source_client *sonarr) { return bs_source_url(sonarr, series_path); }

/* After a 2xx answer: the body parsed, or the reply marked as a bad one. */
static bool parsed(const bs_source_client *sonarr, const char *path, bs_source_reply *reply, bool ok, char *error)
{
    if (!ok) {
        BS_LOG_W("sonarr", "%s", error);
        free(error);
        bs_source_reply_bad(sonarr, path, reply);
        return false;
    }
    free(reply->body);
    reply->body = NULL;
    reply->body_len = 0;
    return true;
}

bool bs_sonarr_series_from_response(const bs_source_client *sonarr, bs_http_response *response, bs_series_list *out,
                                    bs_source_reply *reply)
{
    *out = (bs_series_list){0};
    if (!bs_source_reply_from_response(sonarr, series_path, BS_HTTP_CATALOG_TIMEOUT_MS, response, reply))
        return false;
    char *error = NULL;
    bool ok = bs_sonarr_parse_series(reply->body, reply->body_len, out, &error);
    return parsed(sonarr, series_path, reply, ok, error);
}

static char *episodes_path(int64_t series_id)
{
    return bs_xasprintf("/episode?seriesId=%lld&includeEpisodeFile=true", (long long)series_id);
}

char *bs_sonarr_episodes_url(const bs_source_client *sonarr, int64_t series_id)
{
    char *path = episodes_path(series_id);
    char *url = bs_source_url(sonarr, path);
    free(path);
    return url;
}

bool bs_sonarr_episodes_from_response(const bs_source_client *sonarr, int64_t series_id, const char *series_key,
                                      bs_http_response *response, bs_episode_list *out, bs_source_reply *reply)
{
    *out = (bs_episode_list){0};
    char *path = episodes_path(series_id);
    bool ok = bs_source_reply_from_response(sonarr, path, BS_HTTP_CATALOG_TIMEOUT_MS, response, reply);
    if (ok) {
        char *error = NULL;
        bool good = bs_sonarr_parse_episodes(reply->body, reply->body_len, series_key, out, &error);
        ok = parsed(sonarr, path, reply, good, error);
    }
    free(path);
    return ok;
}

char *bs_sonarr_mediacover_url(const bs_source_client *sonarr, int64_t series_id, const char *role)
{
    /* Sonarr stores clearlogos as PNG and every other cover as JPEG. */
    const char *ext = strcmp(role, "clearlogo") == 0 ? "png" : "jpg";
    char *path = bs_xasprintf("/mediacover/%lld/%s.%s", (long long)series_id, role, ext);
    char *url = bs_source_url(sonarr, path);
    free(path);
    return url;
}
