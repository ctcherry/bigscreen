#include "core/sources/sample_files.h"

#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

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

static bool radarr_samples(const bs_source_client *c, const bs_root_folders *folders, bs_sample_files *out,
                           bs_source_reply *reply)
{
    bs_movie_list movies;
    if (!bs_radarr_movies(c, &movies, reply))
        return false;
    for (size_t i = 0; i < movies.count && !all_found(out); i++) {
        const char *file = movies.items[i].file_path;
        if (!file)
            continue;
        long f = folder_of(folders, file);
        if (f >= 0 && !out->paths[f])
            out->paths[f] = bs_xstrdup(file);
    }
    bs_movie_list_clear(&movies);
    return true;
}

/* The first Episode file path of one Series, or NULL. False when Sonarr
 * couldn't be asked. */
static bool first_episode_file(const bs_source_client *c, int64_t series_id, char **file, bs_source_reply *reply)
{
    char *path = bs_xasprintf("/episodefile?seriesId=%lld", (long long)series_id);
    bs_source_reply r;
    bool ok = bs_source_get(c, path, &r);
    if (ok) {
        yyjson_doc *doc = yyjson_read(r.body, r.body_len, 0);
        yyjson_val *root = yyjson_doc_get_root(doc);
        if (yyjson_is_arr(root)) {
            size_t i, max;
            yyjson_val *ep;
            yyjson_arr_foreach(root, i, max, ep)
            {
                const char *p = yyjson_get_str(yyjson_obj_get(ep, "path"));
                if (p && *p) {
                    *file = bs_xstrdup(p);
                    break;
                }
            }
        } else {
            bs_source_reply_bad(c, path, &r);
            ok = false;
        }
        yyjson_doc_free(doc);
    }
    if (!ok) {
        bs_source_reply_clear(reply);
        *reply = r;
    } else {
        bs_source_reply_clear(&r);
    }
    free(path);
    return ok;
}

static bool sonarr_samples(const bs_source_client *c, const bs_root_folders *folders, bs_sample_files *out,
                           bs_source_reply *reply)
{
    static const char path[] = "/series";
    if (!bs_source_get(c, path, reply))
        return false;
    yyjson_doc *doc = yyjson_read(reply->body, reply->body_len, 0);
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {
        yyjson_doc_free(doc);
        bs_source_reply_bad(c, path, reply);
        return false;
    }
    int *tries = bs_xcalloc(folders->count + 1, sizeof *tries);
    bool ok = true;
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
        if (f < 0 || out->paths[f] || tries[f] >= BS_SAMPLE_SERIES_TRIES)
            continue;
        tries[f]++;
        if (!(ok = first_episode_file(c, yyjson_get_sint(id), &out->paths[f], reply)))
            break;
        if (all_found(out))
            break;
    }
    free(tries);
    yyjson_doc_free(doc);
    return ok;
}

bool bs_sample_files_find(const bs_source_client *client, const bs_root_folders *folders, bs_sample_files *out,
                          bs_source_reply *reply)
{
    *out = (bs_sample_files){.paths = bs_xcalloc(folders->count + 1, sizeof(char *)), .count = folders->count};
    *reply = (bs_source_reply){0};
    if (!folders->count)
        return true;
    bool ok = client->kind == BS_RADARR ? radarr_samples(client, folders, out, reply)
                                        : sonarr_samples(client, folders, out, reply);
    if (ok) {
        free(reply->body);
        reply->body = NULL;
        reply->body_len = 0;
    }
    return ok;
}

void bs_sample_files_clear(bs_sample_files *files)
{
    for (size_t i = 0; i < files->count; i++)
        free(files->paths[i]);
    free(files->paths);
    *files = (bs_sample_files){0};
}

/* ---- For the asynchronous check (core/background_checks.c) ----------------- */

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

bool bs_sample_candidates_from_series(const bs_root_folders *folders, const char *json, size_t len,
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

bool bs_episode_files_first_path(const char *json, size_t len, char **path)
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
