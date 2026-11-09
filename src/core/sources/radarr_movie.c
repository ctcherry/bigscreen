#include "core/sources/radarr_movie.h"

#include <stdlib.h>
#include <string.h>

#include <yyjson.h>

#include "core/log.h"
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

/* ---- Field helpers ------------------------------------------------------ */

static const char *str_of(yyjson_val *obj, const char *key)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    return yyjson_is_str(v) ? yyjson_get_str(v) : NULL;
}

/* A copy of a non-empty string field, or NULL. */
static char *dup_nonempty(yyjson_val *obj, const char *key)
{
    const char *s = str_of(obj, key);
    return s && *s ? bs_xstrdup(s) : NULL;
}

static int64_t int_of(yyjson_val *obj, const char *key)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    return yyjson_is_num(v) ? (int64_t)yyjson_get_num(v) : 0;
}

static bool bool_of(yyjson_val *obj, const char *key) { return yyjson_get_bool(yyjson_obj_get(obj, key)); }

/* A JSON array of the strings in `arr` (or of each element's `field` when
 * the elements are objects). */
static char *string_array_json(yyjson_val *arr, const char *field)
{
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *out = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, out);
    size_t i, n;
    yyjson_val *el;
    yyjson_arr_foreach(arr, i, n, el)
    {
        const char *s = field ? str_of(el, field) : (yyjson_is_str(el) ? yyjson_get_str(el) : NULL);
        if (s && *s)
            yyjson_mut_arr_add_strcpy(doc, out, s);
    }
    char *json = yyjson_mut_write(doc, 0, NULL);
    yyjson_mut_doc_free(doc);
    char *copy = bs_xstrdup(json ? json : "[]");
    free(json);
    return copy;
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

/* "/MediaCover/1/poster.jpg?lastWrite=638431" -> "638431". */
static char *image_token(const char *url)
{
    const char *q = url ? strchr(url, '?') : NULL;
    if (!q)
        return bs_xstrdup("");
    q++;
    static const char *const names[] = {"lastWrite=", "h="};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        for (const char *p = q; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL) {
            size_t n = strlen(names[i]);
            if (strncmp(p, names[i], n) == 0)
                return bs_xstrndup(p + n, strcspn(p + n, "&"));
        }
    }
    return bs_xstrdup(q);
}

static void read_images(yyjson_val *movie, bs_movie *m)
{
    size_t i, n;
    yyjson_val *img;
    yyjson_arr_foreach(yyjson_obj_get(movie, "images"), i, n, img)
    {
        const char *type = str_of(img, "coverType");
        if (!type)
            continue;
        char **slot = strcmp(type, "poster") == 0                                     ? &m->poster_token
                      : strcmp(type, "fanart") == 0                                   ? &m->fanart_token
                      : strcmp(type, "clearlogo") == 0 || strcmp(type, "logo") == 0 ? &m->clearlogo_token
                                                                                      : NULL;
        if (slot && !*slot)
            *slot = image_token(str_of(img, "url"));
    }
}

static void read_file(yyjson_val *movie, bs_movie *m)
{
    m->file_date_added_ms = -1;
    m->has_file = bool_of(movie, "hasFile");
    yyjson_val *file = yyjson_obj_get(movie, "movieFile");
    if (!m->has_file || !yyjson_is_obj(file))
        return;
    m->file_path = dup_nonempty(file, "path");
    m->file_size = int_of(file, "size");
    int64_t ms;
    if (bs_parse_iso8601_ms(str_of(file, "dateAdded"), &ms))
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
    m->tmdb_id = int_of(movie, "tmdbId");
    m->imdb_id = dup_nonempty(movie, "imdbId");
    m->key = movie_key(m->tmdb_id, m->imdb_id);
    m->radarr_id = int_of(movie, "id");
    const char *title = str_of(movie, "title");
    if (!m->key || !title || !*title) {
        BS_LOG_W("radarr", "skipping Radarr movie %lld (\"%s\"): it has no tmdbId or imdbId, or no title",
                 (long long)m->radarr_id, title ? title : "");
        movie_free(m);
        return false;
    }
    m->title = bs_xstrdup(title);
    m->sort_title = dup_nonempty(movie, "sortTitle");
    if (!m->sort_title)
        m->sort_title = bs_xstrdup(title);
    m->original_title = dup_nonempty(movie, "originalTitle");
    m->alternate_titles_json = string_array_json(yyjson_obj_get(movie, "alternateTitles"), "title");
    m->year = (int)int_of(movie, "year");
    m->overview = dup_nonempty(movie, "overview");
    m->runtime_min = (int)int_of(movie, "runtime");
    m->rating = rating_of(movie);
    m->genres_json = string_array_json(yyjson_obj_get(movie, "genres"), NULL);
    m->certification = dup_nonempty(movie, "certification");
    m->monitored = bool_of(movie, "monitored");
    read_file(movie, m);
    read_images(movie, m);
    size_t len;
    char *raw = yyjson_val_write(movie, 0, &len);
    m->raw_json = bs_xstrdup(raw ? raw : "{}");
    free(raw);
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

/* ---- Fetching ------------------------------------------------------------ */
/* A tiny GET over the HTTP port. Ticket 02's shared Catalog Source client
 * replaces this when the two land together. */

static bool radarr_get(const bs_http_port *http, const bs_source_config *radarr, const char *path,
                       bs_http_response *out, char **error)
{
    char *url = bs_xasprintf("%s/api/v3%s", radarr->url, path);
    http->get(http->self,
              &(bs_http_request){.url = url, .api_key = radarr->api_key, .timeout_ms = BS_HTTP_CATALOG_TIMEOUT_MS},
              out);
    bool ok = false;
    switch (out->outcome) {
    case BS_HTTP_OK:
        if (out->status == 401 || out->status == 403)
            *error = bs_xasprintf("Radarr at %s refused the API key (HTTP %ld)", radarr->url, out->status);
        else if (out->status < 200 || out->status > 299)
            *error = bs_xasprintf("Radarr at %s answered HTTP %ld for %s", radarr->url, out->status, path);
        else
            ok = true;
        break;
    case BS_HTTP_TIMEOUT:
        *error = bs_xasprintf("Radarr at %s didn't answer in time", radarr->url);
        break;
    case BS_HTTP_CONNECT_FAILED:
        *error = bs_xasprintf("bigscreen can't reach Radarr at %s (%s)", radarr->url,
                              out->error ? out->error : "connection failed");
        break;
    case BS_HTTP_FAILED:
    default:
        *error = bs_xasprintf("bigscreen can't fetch from Radarr at %s (%s)", radarr->url,
                              out->error ? out->error : "request failed");
        break;
    }
    free(url);
    return ok;
}

bool bs_radarr_fetch_movies(const bs_http_port *http, const bs_source_config *radarr, bs_movie_list *out,
                            char **error)
{
    *out = (bs_movie_list){0};
    *error = NULL;
    if (!http || !http->get) {
        *error = bs_xstrdup("there is no network access yet");
        return false;
    }
    bs_http_response response = {0};
    bool ok = radarr_get(http, radarr, "/movie", &response, error) &&
              bs_radarr_parse_movies(response.body ? response.body : "", response.body_len, out, error);
    bs_http_response_clear(&response);
    return ok;
}
