#include "core/sources/sample_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#include "core/log.h"
#include "core/path_map.h"
#include "core/sources/radarr.h"
#include "core/tunables.h"
#include "core/util.h"

static bool is_below(const char *folder, const char *path)
{
    char *rest = bs_path_below(folder, path);
    bool below = rest && *rest;
    free(rest);
    return below;
}

/* The root folder index `path` belongs to: the deepest folder holding it. */
static long folder_of(const bs_root_folders *folders, const char *path)
{
    long best = -1;
    size_t best_len = 0;
    for (size_t i = 0; i < folders->count; i++) {
        size_t len = strlen(folders->items[i].path);
        if (is_below(folders->items[i].path, path) && (best < 0 || len > best_len)) {
            best = (long)i;
            best_len = len;
        }
    }
    return best;
}

static bool all_found(const bs_sample_files *out)
{
    for (size_t i = 0; i < out->count; i++)
        if (!out->paths[i])
            return false;
    return true;
}

bool bs_sample_files_find(const bs_source_client *client, const bs_root_folders *folders, bs_sample_files *out,
                          bs_source_reply *reply)
{
    *reply = (bs_source_reply){0};
    bs_sample_search search;
    bs_sample_search_begin(&search, client->kind, folders);
    const char *path;
    int timeout_ms;
    bool ok = true;
    while (ok && bs_sample_search_next(&search, &path, &timeout_ms)) {
        bs_source_reply_clear(reply);
        if (!bs_source_get_timeout(client, path, timeout_ms, reply))
            ok = false;
        else if (!bs_sample_search_answer(&search, reply->body, reply->body_len)) {
            bs_source_reply_bad(client, path, reply);
            ok = false;
        }
    }
    if (ok) {
        free(reply->body);
        reply->body = NULL;
        reply->body_len = 0;
    }
    *out = search.files;
    search.files = (bs_sample_files){0};
    bs_sample_search_end(&search);
    return ok;
}

void bs_sample_files_clear(bs_sample_files *files)
{
    for (size_t i = 0; i < files->count; i++)
        free(files->paths[i]);
    free(files->paths);
    *files = (bs_sample_files){0};
}

/* ---- The pieces ------------------------------------------------------------ */

void bs_sample_files_init(bs_sample_files *out, size_t folder_count)
{
    *out = (bs_sample_files){.paths = bs_xcalloc(folder_count + 1, sizeof(char *)), .count = folder_count};
}

bool bs_sample_files_offer(const bs_root_folders *folders, bs_sample_files *files, const char *path)
{
    long f = folder_of(folders, path);
    if (f >= 0 && !files->paths[f])
        files->paths[f] = bs_xstrdup(path);
    return all_found(files);
}

/* Sonarr: the Series worth asking /episodefile about, in /series order, at
 * most BS_SAMPLE_SERIES_TRIES per root folder. False when `json` isn't an
 * array. */
static bool candidates_from_series(const bs_root_folders *folders, const char *json, size_t len,
                                   bs_sample_candidates *out)
{
    *out = (bs_sample_candidates){0};
    yyjson_doc *doc = yyjson_read(json, len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {
        yyjson_doc_free(doc);
        return false;
    }
    int *tries = bs_xcalloc(folders->count + 1, sizeof *tries);
    size_t i, max;
    yyjson_val *series;
    yyjson_arr_foreach(root, i, max, series)
    {
        const char *dir = yyjson_get_str(yyjson_obj_get(series, "path"));
        yyjson_val *id = yyjson_obj_get(series, "id");
        yyjson_val *files = yyjson_ptr_get(series, "/statistics/episodeFileCount");
        if (!dir || !yyjson_is_int(id) || (files && yyjson_get_sint(files) <= 0))
            continue;
        long f = folder_of(folders, dir);
        if (f < 0 || tries[f] >= BS_SAMPLE_SERIES_TRIES)
            continue;
        tries[f]++;
        out->items = bs_xrealloc(out->items, (out->count + 1) * sizeof *out->items);
        out->items[out->count++] = (bs_sample_candidate){.series_id = yyjson_get_sint(id), .folder = (size_t)f};
    }
    free(tries);
    yyjson_doc_free(doc);
    return true;
}

/* The first path in an /episodefile reply (malloc'd), or NULL for none.
 * False when `json` isn't an array. */
static bool episode_files_first_path(const char *json, size_t len, char **path)
{
    *path = NULL;
    yyjson_doc *doc = yyjson_read(json, len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    bool ok = yyjson_is_arr(root);
    size_t i, max;
    yyjson_val *ep;
    if (ok)
        yyjson_arr_foreach(root, i, max, ep)
        {
            const char *p = yyjson_get_str(yyjson_obj_get(ep, "path"));
            if (p && *p) {
                *path = bs_xstrdup(p);
                break;
            }
        }
    yyjson_doc_free(doc);
    return ok;
}

/* ---- The search in steps ----------------------------------------------------- */

void bs_sample_search_begin(bs_sample_search *search, bs_source_kind kind, const bs_root_folders *folders)
{
    *search = (bs_sample_search){.kind = kind, .folders = folders};
    bs_sample_files_init(&search->files, folders->count);
    if (!folders->count)
        search->phase = 3; /* nothing to look for: no request */
}

bool bs_sample_search_next(bs_sample_search *search, const char **path, int *timeout_ms)
{
    switch (search->phase) {
    case 0:
        search->phase = 1;
        snprintf(search->path, sizeof search->path, "%s", search->kind == BS_RADARR ? "/movie" : "/series");
        *timeout_ms = search->kind == BS_RADARR ? BS_HTTP_CATALOG_TIMEOUT_MS : BS_HTTP_TIMEOUT_MS;
        *path = search->path;
        return true;
    case 2:
        /* Sonarr: the next candidate Series whose folder still has no sample. */
        while (search->next_candidate < search->candidates.count &&
               search->files.paths[search->candidates.items[search->next_candidate].folder])
            search->next_candidate++;
        if (search->next_candidate >= search->candidates.count) {
            search->phase = 3;
            return false;
        }
        snprintf(search->path, sizeof search->path, "/episodefile?seriesId=%lld",
                 (long long)search->candidates.items[search->next_candidate].series_id);
        *timeout_ms = BS_HTTP_TIMEOUT_MS;
        *path = search->path;
        return true;
    default:
        return false;
    }
}

static bool radarr_answer(bs_sample_search *search, const char *body, size_t len)
{
    bs_movie_list movies;
    char *error = NULL;
    if (!bs_radarr_parse_movies(body, len, &movies, &error)) {
        BS_LOG_W("radarr", "%s", error);
        free(error);
        return false;
    }
    for (size_t i = 0; i < movies.count; i++) {
        const char *file = movies.items[i].file_path;
        if (file && bs_sample_files_offer(search->folders, &search->files, file))
            break;
    }
    bs_movie_list_clear(&movies);
    return true;
}

bool bs_sample_search_answer(bs_sample_search *search, const char *body, size_t len)
{
    bool ok = false;
    if (search->phase == 1 && search->kind == BS_RADARR) {
        ok = radarr_answer(search, body, len);
        search->phase = 3;
        return ok;
    }
    if (search->phase == 1) {
        ok = candidates_from_series(search->folders, body, len, &search->candidates);
        search->phase = ok ? 2 : 3;
        return ok;
    }
    if (search->phase == 2 && search->next_candidate < search->candidates.count) {
        char *file = NULL;
        ok = episode_files_first_path(body, len, &file);
        if (file)
            bs_sample_files_offer(search->folders, &search->files, file);
        free(file);
        search->next_candidate++;
        if (!ok)
            search->phase = 3;
        return ok;
    }
    return false;
}

const bs_sample_files *bs_sample_search_files(const bs_sample_search *search) { return &search->files; }

void bs_sample_search_end(bs_sample_search *search)
{
    bs_sample_files_clear(&search->files);
    free(search->candidates.items);
    *search = (bs_sample_search){0};
}
