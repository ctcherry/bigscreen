/* `bigscreen --check --files`; see file_check.h. */
#include "core/file_check.h"

#include <stdlib.h>
#include <string.h>

#include "core/failure.h"
#include "core/log.h"
#include "core/path_map.h"
#include "core/sources/radarr.h"
#include "core/sources/sonarr.h"
#include "core/tunables.h"

static void check_one(bs_file_check *out, const bs_config *config, const bs_fs_port *fs, bs_source_scope scope,
                      const char *source_path)
{
    char *mapped = bs_path_map(config->path_map, config->path_map_count, scope, source_path, NULL);
    if (!mapped) {
        bs_ptr_list_push(&out->unmapped, bs_xstrdup(source_path));
        return;
    }
    int err = fs->probe_readable(fs->self, mapped);
    if (++out->checked % BS_FILE_CHECK_PROGRESS_EVERY == 0 && out->progress)
        out->progress(out->progress_ctx, out->checked);
    switch (bs_failure_from_errno(err, true)) {
    case BS_FAILURE_NONE:
        free(mapped);
        return;
    case BS_FAILURE_NOT_FOUND:
        bs_ptr_list_push(&out->not_found, mapped);
        break;
    case BS_FAILURE_PERMISSION:
        bs_ptr_list_push(&out->permission_denied, mapped);
        break;
    default:
        bs_ptr_list_push(&out->read_error, mapped);
        break;
    }
    BS_LOG_D("check", "file %s: errno %d", source_path, err);
}

static void radarr_files(bs_file_check *out, const bs_config *config, const bs_fs_port *fs, const bs_http_port *http)
{
    bs_source_client radarr = bs_radarr_client(http, &config->radarr);
    bs_movie_list movies = {0};
    bs_source_reply reply = {0};
    if (!bs_radarr_movies(&radarr, &movies, &reply)) {
        bs_ptr_list_push(&out->source_errors, bs_xstrdup(reply.message ? reply.message : "Radarr couldn't be asked."));
    } else {
        for (size_t i = 0; i < movies.count; i++) {
            if (!movies.items[i].has_file || !movies.items[i].file_path)
                continue;
            out->movie_files++;
            check_one(out, config, fs, BS_SOURCE_RADARR, movies.items[i].file_path);
        }
    }
    bs_movie_list_clear(&movies);
    bs_source_reply_clear(&reply);
}

static void get(const bs_http_port *http, const char *url, const char *api_key, bs_http_response *response)
{
    *response = (bs_http_response){0};
    http->get(http->self, &(bs_http_request){.url = url, .api_key = api_key, .timeout_ms = BS_HTTP_CATALOG_TIMEOUT_MS},
              response);
}

static void sonarr_files(bs_file_check *out, const bs_config *config, const bs_fs_port *fs, const bs_http_port *http)
{
    bs_source_client sonarr = bs_sonarr_client(http, &config->sonarr);
    bs_series_list series = {0};
    bs_source_reply reply = {0};
    bs_http_response response;
    char *url = bs_sonarr_series_url(&sonarr);
    get(http, url, config->sonarr.api_key, &response);
    free(url);
    bool ok = bs_sonarr_series_from_response(&sonarr, &response, &series, &reply);
    bs_http_response_clear(&response);
    if (!ok) {
        bs_ptr_list_push(&out->source_errors, bs_xstrdup(reply.message ? reply.message : "Sonarr couldn't be asked."));
        bs_source_reply_clear(&reply);
        return;
    }
    bs_source_reply_clear(&reply);
    for (size_t s = 0; s < series.count; s++) {
        url = bs_sonarr_episodes_url(&sonarr, series.items[s].sonarr_id);
        get(http, url, config->sonarr.api_key, &response);
        free(url);
        bs_episode_list eps = {0};
        reply = (bs_source_reply){0};
        if (bs_sonarr_episodes_from_response(&sonarr, series.items[s].sonarr_id, series.items[s].key, &response, &eps,
                                             &reply)) {
            for (size_t f = 0; f < eps.file_count; f++) {
                if (!eps.files[f].path)
                    continue;
                out->episode_files++;
                check_one(out, config, fs, BS_SOURCE_SONARR, eps.files[f].path);
            }
        } else {
            bs_ptr_list_push(&out->source_errors,
                             bs_xstrdup(reply.message ? reply.message : "Sonarr couldn't be asked."));
        }
        bs_http_response_clear(&response);
        bs_source_reply_clear(&reply);
        bs_episode_list_clear(&eps);
    }
    bs_series_list_clear(&series);
}

static int by_path(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void sort(bs_ptr_list *list)
{
    if (list->count > 1)
        qsort(list->items, list->count, sizeof *list->items, by_path);
}

void bs_file_check_run(const bs_config *config, const bs_fs_port *fs, const bs_http_port *http,
                       void (*progress)(void *ctx, size_t checked), void *progress_ctx, bs_file_check *out)
{
    *out = (bs_file_check){.progress = progress, .progress_ctx = progress_ctx};
    radarr_files(out, config, fs, http);
    sonarr_files(out, config, fs, http);
    sort(&out->not_found);
    sort(&out->permission_denied);
    sort(&out->read_error);
    sort(&out->unmapped);
    BS_LOG_I("check", "--files: %zu Movie and %zu Episode files, %zu not found, %zu permission denied, %zu read errors, "
                      "%zu unmapped",
             out->movie_files, out->episode_files, out->not_found.count, out->permission_denied.count,
             out->read_error.count, out->unmapped.count);
}

void bs_file_check_clear(bs_file_check *c)
{
    bs_ptr_list_clear(&c->not_found, free);
    bs_ptr_list_clear(&c->permission_denied, free);
    bs_ptr_list_clear(&c->read_error, free);
    bs_ptr_list_clear(&c->unmapped, free);
    bs_ptr_list_clear(&c->source_errors, free);
}

size_t bs_file_check_failures(const bs_file_check *c)
{
    return c->not_found.count + c->permission_denied.count + c->read_error.count;
}
