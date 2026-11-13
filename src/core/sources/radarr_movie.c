#include "core/sources/radarr_movie.h"

#include <stdlib.h>
#include <string.h>

#include <yyjson.h>

#include "core/log.h"
#include "core/sources/record_json.h"
#include "core/timefmt.h"
#include "core/tunables.h"
#include "core/util.h"

static void movie_free(bs_movie *m)
{
    free(m->key);
    free(m->imdb_id);
    free(m->title);
    free(m->sort_title);
    free(m->original_title);
    free(m->alternate_titles_json);
    free(m->overview);
    free(m->genres_json);
    free(m->certification);
    free(m->file_path);
    free(m->poster_token);
    free(m->fanart_token);
    free(m->clearlogo_token);
    free(m->raw_json);
}

void bs_movie_list_clear(bs_movie_list *list)
{
    for (size_t i = 0; i < list->count; i++)
        movie_free(&list->items[i]);
    free(list->items);
    *list = (bs_movie_list){0};
}

static double rating_of(yyjson_val *movie)
{
    yyjson_val *ratings = yyjson_obj_get(movie, "ratings");
    static const char *const order[] = {"imdb", "tmdb"};
    for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) {
        yyjson_val *r = yyjson_obj_get(ratings, order[i]);
        yyjson_val *value = yyjson_obj_get(r, "value");
        if (yyjson_is_num(value) && yyjson_get_num(value) > 0)
            return yyjson_get_num(value);
    }
    return -1;
}

static void read_file(yyjson_val *movie, bs_movie *m)
{
    m->file_date_added_ms = -1;
    m->has_file = bs_json_bool(movie, "hasFile");
    yyjson_val *file = yyjson_obj_get(movie, "movieFile");
    if (!m->has_file || !yyjson_is_obj(file))
        return;
    m->file_path = bs_json_dup_nonempty(file, "path");
    m->file_size = bs_json_int(file, "size", 0, BS_JSON_ID_MAX);
    int64_t ms;
    if (bs_parse_iso8601_ms(bs_json_str(file, "dateAdded"), &ms))
        m->file_date_added_ms = ms;
}

static char *movie_key(int64_t tmdb_id, const char *imdb_id)
{
    if (tmdb_id > 0)
        return bs_xasprintf("tmdb:%lld", (long long)tmdb_id);
    if (imdb_id)
        return bs_xasprintf("imdb:%s", imdb_id);
    return NULL;
}

static bool read_movie(yyjson_val *movie, bs_movie *m)
{
    *m = (bs_movie){0};
    m->tmdb_id = bs_json_int(movie, "tmdbId", 0, BS_JSON_ID_MAX);
    m->imdb_id = bs_json_dup_nonempty(movie, "imdbId");
    m->key = movie_key(m->tmdb_id, m->imdb_id);
    m->radarr_id = bs_json_int(movie, "id", 0, BS_JSON_ID_MAX);
    const char *title = bs_json_str(movie, "title");
    if (!m->key || !title || !*title) {
        BS_LOG_W("radarr", "skipping Radarr movie %lld (\"%s\"): it has no tmdbId or imdbId, or no title",
                 (long long)m->radarr_id, title ? title : "");
        movie_free(m);
        return false;
    }
    m->title = bs_xstrdup(title);
    m->sort_title = bs_json_dup_nonempty(movie, "sortTitle");
    if (!m->sort_title)
        m->sort_title = bs_xstrdup(title);
    m->original_title = bs_json_dup_nonempty(movie, "originalTitle");
    m->alternate_titles_json = bs_json_string_array(yyjson_obj_get(movie, "alternateTitles"), "title");
    m->year = (int)bs_json_int(movie, "year", 0, BS_JSON_YEAR_MAX);
    m->overview = bs_json_dup_nonempty(movie, "overview");
    m->runtime_min = (int)bs_json_int(movie, "runtime", 0, BS_JSON_RUNTIME_MAX);
    m->rating = rating_of(movie);
    m->genres_json = bs_json_string_array(yyjson_obj_get(movie, "genres"), NULL);
    m->certification = bs_json_dup_nonempty(movie, "certification");
    m->monitored = bs_json_bool(movie, "monitored");
    read_file(movie, m);
    bs_json_image_tokens(yyjson_obj_get(movie, "images"), &m->poster_token, &m->fanart_token, &m->clearlogo_token);
    m->raw_json = bs_json_write(movie);
    return true;
}

bool bs_radarr_parse_movies(const char *json, size_t len, bs_movie_list *out, char **error)
{
    *out = (bs_movie_list){0};
    *error = NULL;
    yyjson_read_err err;
    yyjson_doc *doc = yyjson_read_opts((char *)json, len, 0, NULL, &err);
    if (!doc) {
        *error = bs_xasprintf("Radarr's movie list isn't valid JSON (%s at byte %zu)", err.msg, err.pos);
        return false;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {
        yyjson_doc_free(doc);
        *error = bs_xstrdup("Radarr's movie list isn't a JSON array");
        return false;
    }
    out->cap = yyjson_arr_size(root);
    out->items = bs_xcalloc(out->cap, sizeof *out->items);
    size_t i, n;
    yyjson_val *movie;
    yyjson_arr_foreach(root, i, n, movie)
    {
        if (yyjson_is_obj(movie) && read_movie(movie, &out->items[out->count]))
            out->count++;
    }
    yyjson_doc_free(doc);
    return true;
}
