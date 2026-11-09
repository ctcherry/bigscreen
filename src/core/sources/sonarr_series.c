#include "core/sources/sonarr_series.h"

#include <stdlib.h>
#include <string.h>

#include <yyjson.h>

#include "core/log.h"
#include "core/sources/record_json.h"
#include "core/timefmt.h"
#include "core/util.h"

/* ---- Freeing ------------------------------------------------------------ */

void bs_series_free(bs_series *s)
{
    free(s->key);
    free(s->title);
    free(s->sort_title);
    free(s->alternate_titles_json);
    free(s->overview);
    free(s->genres_json);
    free(s->certification);
    free(s->network);
    free(s->status);
    free(s->stats);
    free(s->poster_token);
    free(s->fanart_token);
    free(s->clearlogo_token);
    free(s->raw_json);
    *s = (bs_series){0};
}

void bs_series_list_clear(bs_series_list *list)
{
    for (size_t i = 0; i < list->count; i++)
        bs_series_free(&list->items[i]);
    free(list->items);
    *list = (bs_series_list){0};
}

static void episode_free(bs_episode *e)
{
    free(e->key);
    free(e->fallback_key);
    free(e->title);
    free(e->air_date);
    free(e->overview);
    free(e->raw_json);
}

void bs_episode_list_clear(bs_episode_list *list)
{
    for (size_t i = 0; i < list->count; i++)
        episode_free(&list->items[i]);
    for (size_t i = 0; i < list->file_count; i++) {
        free(list->files[i].path);
        free(list->files[i].raw_json);
    }
    free(list->items);
    free(list->files);
    free(list->series_key);
    *list = (bs_episode_list){0};
}

const bs_episode_file *bs_episode_list_file(const bs_episode_list *list, int64_t file_id)
{
    for (size_t i = 0; file_id > 0 && i < list->file_count; i++)
        if (list->files[i].sonarr_id == file_id)
            return &list->files[i];
    return NULL;
}

/* ---- Documents ---------------------------------------------------------- */

static yyjson_doc *read_array(const char *json, size_t len, const char *what, char **error)
{
    yyjson_read_err err;
    yyjson_doc *doc = yyjson_read_opts((char *)json, len, 0, NULL, &err);
    if (!doc) {
        *error = bs_xasprintf("Sonarr's %s isn't valid JSON (%s at byte %zu)", what, err.msg, err.pos);
        return NULL;
    }
    if (!yyjson_is_arr(yyjson_doc_get_root(doc))) {
        yyjson_doc_free(doc);
        *error = bs_xasprintf("Sonarr's %s isn't a JSON array", what);
        return NULL;
    }
    return doc;
}

/* ---- Series ------------------------------------------------------------- */

static double rating_of(yyjson_val *series)
{
    yyjson_val *value = yyjson_obj_get(yyjson_obj_get(series, "ratings"), "value");
    return yyjson_is_num(value) && yyjson_get_num(value) > 0 ? yyjson_get_num(value) : -1;
}

/* The Sonarr id plus the statistics of the Series and of each Season: when
 * any of them moves (a file added, upgraded or removed, an Episode added),
 * the light sync re-fetches the Episodes. */
static char *stats_of(yyjson_val *series, int64_t sonarr_id)
{
    char *stats = bs_json_write(yyjson_obj_get(series, "statistics"));
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, arr);
    size_t i, n;
    yyjson_val *season;
    yyjson_arr_foreach(yyjson_obj_get(series, "seasons"), i, n, season)
    {
        yyjson_mut_val *pair = yyjson_mut_arr(doc);
        yyjson_mut_arr_add_int(doc, pair, bs_json_int(season, "seasonNumber"));
        yyjson_mut_arr_append(pair, yyjson_val_mut_copy(doc, yyjson_obj_get(season, "statistics")));
        yyjson_mut_arr_append(arr, pair);
    }
    char *seasons = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    char *out = bs_xasprintf("%lld|%s|%s", (long long)sonarr_id, stats, seasons ? seasons : "[]");
    free(seasons);
    free(stats);
    return out;
}

static bool read_series(yyjson_val *obj, bs_series *s)
{
    *s = (bs_series){0};
    s->sonarr_id = bs_json_int(obj, "id");
    s->tvdb_id = bs_json_int(obj, "tvdbId");
    const char *title = bs_json_str(obj, "title");
    if (s->tvdb_id <= 0 || !title || !*title) {
        BS_LOG_W("sonarr", "skipping Sonarr series %lld (\"%s\"): it has no tvdbId, or no title",
                 (long long)s->sonarr_id, title ? title : "");
        return false;
    }
    s->key = bs_xasprintf("tvdb:%lld", (long long)s->tvdb_id);
    s->title = bs_xstrdup(title);
    s->sort_title = bs_json_dup_nonempty(obj, "sortTitle");
    if (!s->sort_title)
        s->sort_title = bs_xstrdup(title);
    s->alternate_titles_json = bs_json_string_array(yyjson_obj_get(obj, "alternateTitles"), "title");
    s->year = (int)bs_json_int(obj, "year");
    s->overview = bs_json_dup_nonempty(obj, "overview");
    s->runtime_min = (int)bs_json_int(obj, "runtime");
    s->rating = rating_of(obj);
    s->genres_json = bs_json_string_array(yyjson_obj_get(obj, "genres"), NULL);
    s->certification = bs_json_dup_nonempty(obj, "certification");
    s->network = bs_json_dup_nonempty(obj, "network");
    s->status = bs_json_dup_nonempty(obj, "status");
    s->monitored = bs_json_bool(obj, "monitored");
    s->stats = stats_of(obj, s->sonarr_id);
    bs_json_image_tokens(yyjson_obj_get(obj, "images"), &s->poster_token, &s->fanart_token, &s->clearlogo_token);
    s->raw_json = bs_json_write(obj);
    return true;
}

bool bs_sonarr_parse_series(const char *json, size_t len, bs_series_list *out, char **error)
{
    *out = (bs_series_list){0};
    *error = NULL;
    yyjson_doc *doc = read_array(json, len, "series list", error);
    if (!doc)
        return false;
    yyjson_val *root = yyjson_doc_get_root(doc);
    out->items = bs_xcalloc(yyjson_arr_size(root) + 1, sizeof *out->items);
    size_t i, n;
    yyjson_val *obj;
    yyjson_arr_foreach(root, i, n, obj)
    {
        if (yyjson_is_obj(obj) && read_series(obj, &out->items[out->count]))
            out->count++;
        else
            bs_series_free(&out->items[out->count]);
    }
    yyjson_doc_free(doc);
    return true;
}

/* ---- Episodes ----------------------------------------------------------- */

/* The Episode without its episodeFile (the file is kept once, on its own). */
static char *episode_raw_json(yyjson_val *obj)
{
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *copy = yyjson_val_mut_copy(doc, obj);
    yyjson_mut_obj_remove_key(copy, "episodeFile");
    yyjson_mut_doc_set_root(doc, copy);
    char *raw = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    char *out = bs_xstrdup(raw ? raw : "{}");
    free(raw);
    return out;
}

static void add_file(bs_episode_list *list, yyjson_val *file, size_t *cap)
{
    int64_t id = bs_json_int(file, "id");
    if (id <= 0 || bs_episode_list_file(list, id))
        return;
    if (list->file_count == *cap) {
        *cap = *cap ? *cap * 2 : 16;
        list->files = bs_xrealloc(list->files, *cap * sizeof *list->files);
    }
    bs_episode_file *f = &list->files[list->file_count++];
    *f = (bs_episode_file){
        .sonarr_id = id,
        .path = bs_json_dup_nonempty(file, "path"),
        .size = bs_json_int(file, "size"),
        .date_added_ms = -1,
        .raw_json = bs_json_write(file),
    };
    int64_t ms;
    if (bs_parse_iso8601_ms(bs_json_str(file, "dateAdded"), &ms))
        f->date_added_ms = ms;
}

static bool read_episode(yyjson_val *obj, const char *series_key, bs_episode *e)
{
    yyjson_val *season = yyjson_obj_get(obj, "seasonNumber");
    yyjson_val *number = yyjson_obj_get(obj, "episodeNumber");
    if (!yyjson_is_num(season) || !yyjson_is_num(number)) {
        BS_LOG_W("sonarr", "skipping Sonarr episode %lld of %s: it has no Season or episode number",
                 (long long)bs_json_int(obj, "id"), series_key);
        return false;
    }
    *e = (bs_episode){
        .sonarr_id = bs_json_int(obj, "id"),
        .tvdb_id = bs_json_int(obj, "tvdbId"),
        .season = (int)yyjson_get_num(season),
        .number = (int)yyjson_get_num(number),
        .title = bs_json_dup_nonempty(obj, "title"),
        .air_date = bs_json_dup_nonempty(obj, "airDate"),
        .air_ms = -1,
        .runtime_min = (int)bs_json_int(obj, "runtime"),
        .overview = bs_json_dup_nonempty(obj, "overview"),
        .monitored = bs_json_bool(obj, "monitored"),
    };
    e->fallback_key = bs_xasprintf("%s:s%02de%02d", series_key, e->season, e->number);
    e->key = e->tvdb_id > 0 ? bs_xasprintf("%s:ep:%lld", series_key, (long long)e->tvdb_id)
                            : bs_xstrdup(e->fallback_key);
    int64_t ms;
    if (bs_parse_iso8601_ms(bs_json_str(obj, "airDateUtc"), &ms))
        e->air_ms = ms;
    int64_t file_id = bs_json_int(obj, "episodeFileId");
    if (bs_json_bool(obj, "hasFile") && file_id > 0)
        e->file_id = file_id;
    e->raw_json = episode_raw_json(obj);
    return true;
}

bool bs_sonarr_parse_episodes(const char *json, size_t len, const char *series_key, bs_episode_list *out,
                              char **error)
{
    *out = (bs_episode_list){0};
    *error = NULL;
    yyjson_doc *doc = read_array(json, len, "episode list", error);
    if (!doc)
        return false;
    yyjson_val *root = yyjson_doc_get_root(doc);
    out->series_key = bs_xstrdup(series_key);
    out->items = bs_xcalloc(yyjson_arr_size(root) + 1, sizeof *out->items);
    size_t file_cap = 0;
    size_t i, n;
    yyjson_val *obj;
    yyjson_arr_foreach(root, i, n, obj)
    {
        if (!yyjson_is_obj(obj) || !read_episode(obj, series_key, &out->items[out->count]))
            continue;
        bs_episode *e = &out->items[out->count++];
        yyjson_val *file = yyjson_obj_get(obj, "episodeFile");
        if (e->file_id && yyjson_is_obj(file))
            add_file(out, file, &file_cap);
    }
    /* An Episode whose file wasn't included has nothing to play. */
    for (size_t k = 0; k < out->count; k++)
        if (out->items[k].file_id && !bs_episode_list_file(out, out->items[k].file_id))
            out->items[k].file_id = 0;
    yyjson_doc_free(doc);
    return true;
}
