#include "core/artwork.h"

#include <stdlib.h>
#include <string.h>

#include "core/library.h"
#include "core/log.h"
#include "core/sources/radarr.h"
#include "core/sources/sonarr.h"

#define TITLE_CARD_PREFIX "title:"

char *bs_artwork_radarr_handle(int64_t radarr_id, const char *role, const char *token)
{
    return bs_xasprintf("radarr:%lld:%s:%s", (long long)radarr_id, role, token);
}

char *bs_artwork_sonarr_handle(int64_t sonarr_id, const char *role, const char *token)
{
    return bs_xasprintf("sonarr:%lld:%s:%s", (long long)sonarr_id, role, token);
}

char *bs_artwork_title_card_handle(const char *key, const char *title, int year)
{
    /* FNV-1a over what the card shows, so a retitled Movie gets a new card. */
    uint32_t h = 2166136261u;
    char *text = bs_xasprintf("%s\x1f%d", title ? title : "", year);
    for (const unsigned char *p = (const unsigned char *)text; *p; p++)
        h = (h ^ *p) * 16777619u;
    free(text);
    return bs_xasprintf(TITLE_CARD_PREFIX "%s:%08x", key, h);
}

static bool is_title_card(const char *handle)
{
    return strncmp(handle, TITLE_CARD_PREFIX, strlen(TITLE_CARD_PREFIX)) == 0;
}

static void push_handles(bs_ptr_list *out, const char *poster, const char *fanart, const char *clearlogo)
{
    const char *h[] = {poster, fanart, clearlogo};
    for (size_t r = 0; r < 3; r++)
        if (h[r])
            bs_ptr_list_push(out, bs_xstrdup(h[r]));
}

bool bs_artwork_catalog_handles(sqlite3 *db, bs_ptr_list *out)
{
    *out = (bs_ptr_list){0};
    bs_library_movies movies;
    bool movies_ok = bs_catalog_movies_az(db, &movies);
    if (movies_ok) {
        for (size_t i = 0; i < movies.count; i++)
            push_handles(out, movies.items[i].poster, movies.items[i].fanart, movies.items[i].clearlogo);
        bs_library_movies_clear(&movies);
    }
    bs_library_series_list series;
    bool series_ok = bs_catalog_series_az(db, &series);
    if (series_ok) {
        for (size_t i = 0; i < series.count; i++)
            push_handles(out, series.items[i].poster, series.items[i].fanart, series.items[i].clearlogo);
        bs_library_series_list_clear(&series);
    }
    return movies_ok && series_ok;
}

/* One Title's art, whichever source it's from. */
typedef struct art_title {
    int64_t source_id; /* Radarr or Sonarr id, for mediacover */
    const char *poster, *fanart, *clearlogo;
    const char *title;
    int year;
} art_title;

typedef char *(*mediacover_url_fn)(const bs_source_client *client, int64_t id, const char *role);

/* Posters first (they are what the grids show), then fanart, then
 * clearlogos, each in the order given. */
static void request_titles(const art_title *titles, size_t count, const bs_source_client *client,
                           mediacover_url_fn url_of, const bs_artwork_port *port)
{
    const char *api_key = client->config->api_key;
    for (size_t i = 0; i < count; i++) {
        const art_title *t = &titles[i];
        bs_artwork_job job = {.handle = t->poster, .backdrop_fallback = t->fanart == NULL};
        char *url = NULL;
        if (is_title_card(t->poster)) {
            job.role = BS_ARTWORK_TITLE_CARD;
            job.title = t->title;
            job.year = t->year;
        } else {
            job.role = BS_ARTWORK_POSTER;
            job.url = url = url_of(client, t->source_id, "poster");
            job.api_key = api_key;
        }
        port->request(port->self, &job);
        free(url);
    }
    static const struct {
        bs_artwork_role role;
        const char *name;
    } fetched[] = {{BS_ARTWORK_FANART, "fanart"}, {BS_ARTWORK_CLEARLOGO, "clearlogo"}};
    for (size_t f = 0; f < sizeof fetched / sizeof fetched[0]; f++) {
        for (size_t i = 0; i < count; i++) {
            const art_title *t = &titles[i];
            const char *handle = fetched[f].role == BS_ARTWORK_FANART ? t->fanart : t->clearlogo;
            if (!handle)
                continue;
            char *url = url_of(client, t->source_id, fetched[f].name);
            port->request(port->self,
                          &(bs_artwork_job){.handle = handle, .role = fetched[f].role, .url = url, .api_key = api_key});
            free(url);
        }
    }
}

void bs_artwork_request_library(sqlite3 *db, const bs_source_config *radarr, const bs_artwork_port *port)
{
    if (!port || !port->request)
        return;
    bs_library_movies movies;
    if (!bs_library_movies_az(db, &movies))
        return;
    art_title *titles = bs_xcalloc(movies.count + 1, sizeof *titles);
    for (size_t i = 0; i < movies.count; i++) {
        const bs_library_movie *m = &movies.items[i];
        titles[i] = (art_title){m->radarr_id, m->poster, m->fanart, m->clearlogo, m->title, m->year};
    }
    bs_source_client client = bs_radarr_client(NULL, radarr);
    request_titles(titles, movies.count, &client, bs_radarr_mediacover_url, port);
    BS_LOG_D("artwork", "asked for the art of %zu Movies", movies.count);
    free(titles);
    bs_library_movies_clear(&movies);
}

void bs_artwork_request_series(sqlite3 *db, const bs_source_config *sonarr, const bs_artwork_port *port)
{
    if (!port || !port->request)
        return;
    bs_library_series_list series;
    if (!bs_library_series_az(db, &series))
        return;
    art_title *titles = bs_xcalloc(series.count + 1, sizeof *titles);
    for (size_t i = 0; i < series.count; i++) {
        const bs_library_series *s = &series.items[i];
        titles[i] = (art_title){s->sonarr_id, s->poster, s->fanart, s->clearlogo, s->title, s->year};
    }
    bs_source_client client = bs_sonarr_client(NULL, sonarr);
    request_titles(titles, series.count, &client, bs_sonarr_mediacover_url, port);
    BS_LOG_D("artwork", "asked for the art of %zu Series", series.count);
    free(titles);
    bs_library_series_list_clear(&series);
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

void bs_artwork_forget_gone(const bs_ptr_list *before, const bs_ptr_list *after, const bs_artwork_port *port)
{
    if (!port || !port->forget || !before->count)
        return;
    char **sorted = bs_xmalloc((after->count + 1) * sizeof *sorted);
    if (after->count)
        memcpy(sorted, after->items, after->count * sizeof *sorted);
    qsort(sorted, after->count, sizeof *sorted, cmp_str);
    size_t forgotten = 0;
    for (size_t i = 0; i < before->count; i++) {
        const char *h = before->items[i];
        if (!bsearch(&h, sorted, after->count, sizeof *sorted, cmp_str)) {
            port->forget(port->self, h);
            forgotten++;
        }
    }
    free(sorted);
    if (forgotten)
        BS_LOG_I("artwork", "forgot %zu images of removed Titles or replaced images", forgotten);
}

void bs_artwork_keep_catalog(sqlite3 *db, const bs_artwork_port *port)
{
    if (!port || !port->keep_only)
        return;
    bs_ptr_list all;
    bool whole = bs_artwork_catalog_handles(db, &all);
    if (!whole)
        BS_LOG_W("artwork", "the catalog's images couldn't all be listed; no sweep of the art cache this run");
    else if (all.count)
        port->keep_only(port->self, (const char *const *)all.items, all.count);
    bs_ptr_list_clear(&all, free);
}
