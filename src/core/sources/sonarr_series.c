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
    if (file_id <= 0)
        return NULL;
    if (list->files_sorted) {
        size_t lo = 0, hi = list->file_count;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (list->files[mid].sonarr_id == file_id)
                return &list->files[mid];
            if (list->files[mid].sonarr_id < file_id)
                lo = mid + 1;
            else
                hi = mid;
        }
        return NULL;
    }
    for (size_t i = 0; i < list->file_count; i++)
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

/* The Sonarr id plus the statistics of the Series and of each Season, and
 * the Series folder: when any of them moves (a file added, upgraded or
 * removed, an Episode added, the Series moved to another folder), the
 * light sync re-fetches the Episodes. */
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
        yyjson_mut_arr_add_int(doc, pair, bs_json_int(season, "seasonNumber", 0, BS_JSON_NUMBER_MAX));
        yyjson_mut_arr_append(pair, yyjson_val_mut_copy(doc, yyjson_obj_get(season, "statistics")));
        yyjson_mut_arr_append(arr, pair);
    }
    char *seasons = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    const char *path = bs_json_str(series, "path");
    char *out = bs_xasprintf("%lld|%s|%s|%s", (long long)sonarr_id, stats, seasons ? seasons : "[]", path ? path : "");
    free(seasons);
    free(stats);
    return out;
}

static bool read_series(yyjson_val *obj, bs_series *s)
{
    *s = (bs_series){0};
    s->sonarr_id = bs_json_int(obj, "id", 0, BS_JSON_ID_MAX);
    s->tvdb_id = bs_json_int(obj, "tvdbId", 0, BS_JSON_ID_MAX);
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
    s->year = (int)bs_json_int(obj, "year", 0, BS_JSON_YEAR_MAX);
    s->overview = bs_json_dup_nonempty(obj, "overview");
    s->runtime_min = (int)bs_json_int(obj, "runtime", 0, BS_JSON_RUNTIME_MAX);
    s->rating = rating_of(obj);
    s->genres_json = bs_json_string_array(yyjson_obj_get(obj, "genres"), NULL);
    s->certification = bs_json_dup_nonempty(obj, "certification");
    s->network = bs_json_dup_nonempty(obj, "network");
    s->status = bs_json_dup_nonempty(obj, "status");
    s->monitored = bs_json_bool(obj, "monitored");
    s->stats = stats_of(obj, s->sonarr_id);
    yyjson_val *files = yyjson_ptr_get(obj, "/statistics/episodeFileCount");
    s->file_count = yyjson_is_int(files) && yyjson_get_sint(files) >= 0 ? yyjson_get_sint(files) : -1;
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
    int64_t id = bs_json_int(file, "id", 0, BS_JSON_ID_MAX);
    if (id <= 0)
        return;
    if (list->file_count == *cap) {
        *cap = *cap ? *cap * 2 : 16;
        list->files = bs_xrealloc(list->files, *cap * sizeof *list->files);
    }
    bs_episode_file *f = &list->files[list->file_count++];
    *f = (bs_episode_file){
        .sonarr_id = id,
        .path = bs_json_dup_nonempty(file, "path"),
        .size = bs_json_int(file, "size", 0, BS_JSON_ID_MAX),
        .date_added_ms = -1,
        .raw_json = bs_json_write(file),
    };
    int64_t ms;
    if (bs_parse_iso8601_ms(bs_json_str(file, "dateAdded"), &ms))
        f->date_added_ms = ms;
}

static int file_id_cmp(const void *a, const void *b)
{
    int64_t x = ((const bs_episode_file *)a)->sonarr_id, y = ((const bs_episode_file *)b)->sonarr_id;
    return x < y ? -1 : x > y;
}

/* Orders the files by id and drops the repeats (a file shared by several
 * Episodes comes once per Episode; the records are the same), so a lookup
 * is a binary search. */
static void sort_files(bs_episode_list *list)
{
    if (list->file_count > 1)
        qsort(list->files, list->file_count, sizeof *list->files, file_id_cmp);
    size_t kept = 0;
    for (size_t i = 0; i < list->file_count; i++) {
        if (kept && list->files[kept - 1].sonarr_id == list->files[i].sonarr_id) {
            free(list->files[i].path);
            free(list->files[i].raw_json);
            continue;
        }
        list->files[kept++] = list->files[i];
    }
    list->file_count = kept;
    list->files_sorted = true;
}

static bool read_episode(yyjson_val *obj, const char *series_key, bs_episode *e)
{
    int64_t season, number;
    if (!bs_json_int_in(obj, "seasonNumber", 0, BS_JSON_NUMBER_MAX, &season) ||
        !bs_json_int_in(obj, "episodeNumber", 0, BS_JSON_NUMBER_MAX, &number)) {
        BS_LOG_W("sonarr", "skipping Sonarr episode %lld of %s: it has no Season or episode number, or one that is not a small whole number",
                 (long long)bs_json_int(obj, "id", 0, BS_JSON_ID_MAX), series_key);
        return false;
    }
    *e = (bs_episode){
        .sonarr_id = bs_json_int(obj, "id", 0, BS_JSON_ID_MAX),
        .tvdb_id = bs_json_int(obj, "tvdbId", 0, BS_JSON_ID_MAX),
        .season = (int)season,
        .number = (int)number,
        .title = bs_json_dup_nonempty(obj, "title"),
        .air_date = bs_json_dup_nonempty(obj, "airDate"),
        .air_ms = -1,
        .runtime_min = (int)bs_json_int(obj, "runtime", 0, BS_JSON_RUNTIME_MAX),
        .overview = bs_json_dup_nonempty(obj, "overview"),
        .monitored = bs_json_bool(obj, "monitored"),
    };
    e->fallback_key = bs_xasprintf("%s:s%02de%02d", series_key, e->season, e->number);
    e->key = e->tvdb_id > 0 ? bs_xasprintf("%s:ep:%lld", series_key, (long long)e->tvdb_id)
                            : bs_xstrdup(e->fallback_key);
    int64_t ms;
    if (bs_parse_iso8601_ms(bs_json_str(obj, "airDateUtc"), &ms))
        e->air_ms = ms;
    int64_t file_id = bs_json_int(obj, "episodeFileId", 0, BS_JSON_ID_MAX);
    if (bs_json_bool(obj, "hasFile") && file_id > 0)
        e->file_id = file_id;
    e->raw_json = episode_raw_json(obj);
    return true;
}

/* The keys taken so far: open addressing over the Episodes already kept. */
static size_t key_hash(const char *k)
{
    size_t h = 1469598103934665603ULL;
    for (; *k; k++)
        h = (h ^ (unsigned char)*k) * 1099511628211ULL;
    return h;
}

/* True when `list`'s item `idx` has a key an earlier item holds (and so
 * isn't kept); otherwise records it in `slots` (size a power of two). */
static bool key_taken(const bs_episode_list *list, size_t *slots, size_t mask, size_t idx)
{
    const char *key = list->items[idx].key;
    for (size_t h = key_hash(key) & mask;; h = (h + 1) & mask) {
        if (!slots[h]) {
            slots[h] = idx + 1;
            return false;
        }
        if (strcmp(list->items[slots[h] - 1].key, key) == 0)
            return true;
    }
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
    size_t file_cap = 0, dropped = 0;
    size_t mask = 15;
    while (mask < yyjson_arr_size(root) * 2)
        mask = mask * 2 + 1;
    size_t *slots = bs_xcalloc(mask + 1, sizeof *slots);
    size_t i, n;
    yyjson_val *obj;
    yyjson_arr_foreach(root, i, n, obj)
    {
        if (!yyjson_is_obj(obj) || !read_episode(obj, series_key, &out->items[out->count]))
            continue;
        /* Two records with one key would be one row in the catalog, and the
         * stored count would never match the fetched one: keep the first. */
        if (key_taken(out, slots, mask, out->count)) {
            episode_free(&out->items[out->count]);
            out->items[out->count] = (bs_episode){0};
            dropped++;
            continue;
        }
        bs_episode *e = &out->items[out->count++];
        yyjson_val *file = yyjson_obj_get(obj, "episodeFile");
        if (e->file_id && yyjson_is_obj(file))
            add_file(out, file, &file_cap);
    }
    free(slots);
    if (dropped)
        BS_LOG_W("sonarr", "%s: %zu Episode record%s repeated an earlier one's key and %s ignored", series_key, dropped,
                 dropped == 1 ? "" : "s", dropped == 1 ? "was" : "were");
    sort_files(out);
    /* An Episode whose file wasn't included has nothing to play. */
    for (size_t k = 0; k < out->count; k++)
        if (out->items[k].file_id && !bs_episode_list_file(out, out->items[k].file_id))
            out->items[k].file_id = 0;
    yyjson_doc_free(doc);
    return true;
}
