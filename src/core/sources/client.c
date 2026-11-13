#include "core/sources/client.h"

#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#include "core/log.h"
#include "core/sources/record_json.h"
#include "core/timefmt.h"
#include "core/tunables.h"
#include "core/util.h"

const char *bs_source_key(bs_source_kind kind) { return kind == BS_SONARR ? "sonarr" : "radarr"; }
const char *bs_source_name(bs_source_kind kind) { return kind == BS_SONARR ? "Sonarr" : "Radarr"; }

static const char *key_name(const bs_source_client *c)
{
    return c->config->api_key_file ? "api_key_file" : "api_key";
}

static void fail(bs_source_reply *out, bs_source_error error, char *message)
{
    out->error = error;
    free(out->message);
    out->message = message;
}

bool bs_source_get(const bs_source_client *c, const char *path, bs_source_reply *out)
{
    return bs_source_get_timeout(c, path, BS_HTTP_TIMEOUT_MS, out);
}

char *bs_source_url(const bs_source_client *c, const char *path)
{
    return bs_xasprintf("%s%s%s", c->config->url, c->api_root, path);
}

bool bs_source_get_timeout(const bs_source_client *c, const char *path, int timeout_ms, bs_source_reply *out)
{
    char *url = bs_source_url(c, path);
    bs_http_response res = {0};
    c->http->get(c->http->self,
                 &(bs_http_request){.url = url, .api_key = c->config->api_key, .timeout_ms = timeout_ms},
                 &res);
    bool ok = bs_source_reply_from_response(c, path, timeout_ms, &res, out);
    bs_http_response_clear(&res);
    free(url);
    return ok;
}

bool bs_source_reply_from_response(const bs_source_client *c, const char *path, int timeout_ms,
                                   bs_http_response *res, bs_source_reply *out)
{
    *out = (bs_source_reply){0};
    char *base = bs_url_display(c->config->url);
    const char *detail = res->error && *res->error ? res->error : NULL;
    switch (res->outcome) {
    case BS_HTTP_OK:
        out->status = res->status;
        if (res->status >= 200 && res->status < 300) {
            out->body = res->body ? res->body : bs_xstrdup("");
            out->body_len = res->body ? res->body_len : 0;
            res->body = NULL;
            res->body_len = 0;
        } else if (res->status == 401 || res->status == 403) {
            fail(out, BS_SOURCE_WRONG_KEY,
                 bs_xasprintf("%s at %s rejected the API key. Copy the key from %s's Settings > General into %s.%s.",
                              c->name, base, c->name, c->key, key_name(c)));
        } else {
            fail(out, BS_SOURCE_HTTP_STATUS,
                 bs_xasprintf("%s at %s answered HTTP %ld to %s%s. Check %s.url (including any URL base) and %s's logs.",
                              c->name, base, res->status, c->api_root, path, c->key, c->name));
        }
        break;
    case BS_HTTP_TIMEOUT:
        fail(out, BS_SOURCE_TIMEOUT,
             bs_xasprintf("%s at %s didn't answer within %d seconds. Check %s.url and that %s is running.", c->name,
                          base, timeout_ms / 1000, c->key, c->name));
        break;
    case BS_HTTP_CONNECT_FAILED:
        fail(out, BS_SOURCE_UNREACHABLE,
             bs_xasprintf("Can't reach %s at %s (%s). Check %s.url and that %s is running.", c->name, base,
                          detail ? detail : "connection failed", c->key, c->name));
        break;
    case BS_HTTP_FAILED:
        fail(out, BS_SOURCE_FAILED,
             bs_xasprintf("Can't talk to %s at %s (%s). Check %s.url.", c->name, base, detail ? detail : "request failed",
                          c->key));
        break;
    }
    free(base);
    if (out->error)
        BS_LOG_W("source", "GET %s%s: %s", c->api_root, path, out->message);
    else
        BS_LOG_D("source", "GET %s%s: HTTP %ld, %zu bytes", c->api_root, path, out->status, out->body_len);
    return out->error == BS_SOURCE_OK;
}

void bs_source_reply_bad(const bs_source_client *c, const char *path, bs_source_reply *reply)
{
    free(reply->body);
    reply->body = NULL;
    reply->body_len = 0;
    char *base = bs_url_display(c->config->url);
    fail(reply, BS_SOURCE_BAD_REPLY,
         bs_xasprintf("%s at %s sent a reply to %s%s that bigscreen doesn't understand. Check that %s.url points at %s.",
                      c->name, base, c->api_root, path, c->key, c->name));
    free(base);
    BS_LOG_W("source", "%s", reply->message);
}

void bs_source_reply_clear(bs_source_reply *reply)
{
    free(reply->body);
    free(reply->message);
    *reply = (bs_source_reply){0};
}

/* ---- System status and root folders --------------------------------------- */

static char *json_str(yyjson_val *obj, const char *key)
{
    const char *s = yyjson_get_str(yyjson_obj_get(obj, key));
    return s ? bs_xstrdup(s) : NULL;
}

const char bs_path_system_status[] = "/system/status";
const char bs_path_root_folders[] = "/rootfolder";

/* The parsing halves take a reply that is already a good answer, so the
 * asynchronous background check (core/background_checks.c) can use them. */
bool bs_source_system_status_parse(const bs_source_client *c, bs_system_status *out, bs_source_reply *reply)
{
    static const char path[] = "/system/status";
    *out = (bs_system_status){0};
    yyjson_doc *doc = yyjson_read(reply->body, reply->body_len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root) || !yyjson_is_str(yyjson_obj_get(root, "version"))) {
        yyjson_doc_free(doc);
        bs_source_reply_bad(c, path, reply);
        return false;
    }
    out->app_name = json_str(root, "appName");
    out->version = json_str(root, "version");
    out->raw_json = reply->body;
    reply->body = NULL;
    yyjson_doc_free(doc);
    return true;
}

bool bs_source_root_folders_parse(const bs_source_client *c, bs_root_folders *out, bs_source_reply *reply)
{
    static const char path[] = "/rootfolder";
    *out = (bs_root_folders){0};
    yyjson_doc *doc = yyjson_read(reply->body, reply->body_len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {
        yyjson_doc_free(doc);
        bs_source_reply_bad(c, path, reply);
        return false;
    }
    out->items = bs_xcalloc(yyjson_arr_size(root) + 1, sizeof *out->items);
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach(root, i, max, v)
    {
        const char *p = yyjson_get_str(yyjson_obj_get(v, "path"));
        if (!p || !*p)
            continue;
        yyjson_val *acc = yyjson_obj_get(v, "accessible");
        out->items[out->count++] = (bs_root_folder){
            .path = bs_xstrdup(p),
            .accessible = acc ? yyjson_get_bool(acc) : true,
        };
    }
    out->raw_json = reply->body;
    reply->body = NULL;
    yyjson_doc_free(doc);
    return true;
}

bool bs_source_system_status(const bs_source_client *c, bs_system_status *out, bs_source_reply *reply)
{
    *out = (bs_system_status){0};
    return bs_source_get(c, bs_path_system_status, reply) && bs_source_system_status_parse(c, out, reply);
}

bool bs_source_root_folders(const bs_source_client *c, bs_root_folders *out, bs_source_reply *reply)
{
    *out = (bs_root_folders){0};
    return bs_source_get(c, bs_path_root_folders, reply) && bs_source_root_folders_parse(c, out, reply);
}

/* ---- history/since (the quick check) ---------------------------------------- */

static const char history_path[] = "/history/since";

char *bs_source_history_url(const bs_source_client *c, int64_t since_ms)
{
    char date[32];
    bs_format_iso8601(since_ms, date, sizeof date);
    char *path = bs_xasprintf("%s?date=%s", history_path, date);
    char *url = bs_source_url(c, path);
    free(path);
    return url;
}

/* Events that leave every file as it was. */
static bool changes_nothing(const char *event)
{
    static const char *const quiet[] = {"grabbed", "downloadFailed", "downloadIgnored"};
    for (size_t i = 0; event && i < sizeof quiet / sizeof quiet[0]; i++)
        if (strcmp(event, quiet[i]) == 0)
            return true;
    return false;
}

void bs_id_list_clear(bs_id_list *list)
{
    free(list->items);
    *list = (bs_id_list){0};
}

static void add_id(bs_id_list *list, int64_t id)
{
    for (size_t i = 0; i < list->count; i++)
        if (list->items[i] == id)
            return;
    list->items = bs_xrealloc(list->items, (list->count + 1) * sizeof *list->items);
    list->items[list->count++] = id;
}

bool bs_source_history_from_response(const bs_source_client *c, bs_http_response *response, int64_t seen_ms,
                                     size_t *found, int64_t *newest_ms, bs_id_list *series_ids,
                                     bs_source_reply *reply)
{
    *found = 0;
    *newest_ms = -1;
    if (!bs_source_reply_from_response(c, history_path, BS_HTTP_TIMEOUT_MS, response, reply))
        return false;
    yyjson_doc *doc = yyjson_read(reply->body, reply->body_len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {
        yyjson_doc_free(doc);
        bs_source_reply_bad(c, history_path, reply);
        return false;
    }
    size_t i, max;
    yyjson_val *v;
    yyjson_arr_foreach(root, i, max, v)
    {
        int64_t date;
        bool dated = bs_parse_iso8601_ms(yyjson_get_str(yyjson_obj_get(v, "date")), &date);
        if (dated && date > *newest_ms)
            *newest_ms = date;
        /* The next request reaches back past the newest record (the
         * overlap), so one already counted comes again: it isn't news. */
        if (changes_nothing(yyjson_get_str(yyjson_obj_get(v, "eventType"))) || (dated && date <= seen_ms))
            continue;
        (*found)++;
        int64_t series = bs_json_int(v, "seriesId", 1, BS_JSON_ID_MAX);
        if (series_ids && series > 0)
            add_id(series_ids, series);
    }
    yyjson_doc_free(doc);
    free(reply->body);
    reply->body = NULL;
    reply->body_len = 0;
    return true;
}

void bs_system_status_clear(bs_system_status *status)
{
    free(status->app_name);
    free(status->version);
    free(status->raw_json);
    *status = (bs_system_status){0};
}

void bs_root_folders_clear(bs_root_folders *folders)
{
    for (size_t i = 0; i < folders->count; i++)
        free(folders->items[i].path);
    free(folders->items);
    free(folders->raw_json);
    *folders = (bs_root_folders){0};
}
