#include "core/artwork.h"

#include <stdlib.h>
#include <string.h>

#include "core/library.h"
#include "core/log.h"
#include "core/sources/radarr.h"

#define TITLE_CARD_PREFIX "title:"

char *bs_artwork_radarr_handle(int64_t radarr_id, const char *role, const char *token)
{
    return bs_xasprintf("radarr:%lld:%s:%s", (long long)radarr_id, role, token);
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

void bs_artwork_catalog_handles(sqlite3 *db, bs_ptr_list *out)
{
    *out = (bs_ptr_list){0};
    bs_library_movies movies;
    if (!bs_catalog_movies_az(db, &movies))
        return;
    for (size_t i = 0; i < movies.count; i++) {
        char *h[] = {movies.items[i].poster, movies.items[i].fanart, movies.items[i].clearlogo};
        for (size_t r = 0; r < 3; r++)
            if (h[r])
                bs_ptr_list_push(out, bs_xstrdup(h[r]));
    }
    bs_library_movies_clear(&movies);
}

void bs_artwork_request_library(sqlite3 *db, const bs_source_config *radarr, const bs_artwork_port *port)
{
    if (!port || !port->request)
        return;
    bs_library_movies movies;
    if (!bs_library_movies_az(db, &movies))
        return;
    bs_source_client client = bs_radarr_client(NULL, radarr);
    /* Posters first: they are what the grids show. */
    for (size_t i = 0; i < movies.count; i++) {
        const bs_library_movie *m = &movies.items[i];
        bs_artwork_job job = {.handle = m->poster, .backdrop_fallback = m->fanart == NULL};
        char *url = NULL;
        if (is_title_card(m->poster)) {
            job.role = BS_ARTWORK_TITLE_CARD;
            job.title = m->title;
            job.year = m->year;
        } else {
            job.role = BS_ARTWORK_POSTER;
            job.url = url = bs_radarr_mediacover_url(&client, m->radarr_id, "poster");
            job.api_key = radarr->api_key;
        }
        port->request(port->self, &job);
        free(url);
    }
    static const struct {
        bs_artwork_role role;
        const char *name;
    } fetched[] = {{BS_ARTWORK_FANART, "fanart"}, {BS_ARTWORK_CLEARLOGO, "clearlogo"}};
    for (size_t f = 0; f < sizeof fetched / sizeof fetched[0]; f++) {
        for (size_t i = 0; i < movies.count; i++) {
            const bs_library_movie *m = &movies.items[i];
            const char *handle = fetched[f].role == BS_ARTWORK_FANART ? m->fanart : m->clearlogo;
            if (!handle)
                continue;
            char *url = bs_radarr_mediacover_url(&client, m->radarr_id, fetched[f].name);
            port->request(port->self,
                          &(bs_artwork_job){
                              .handle = handle, .role = fetched[f].role, .url = url, .api_key = radarr->api_key});
            free(url);
        }
    }
    BS_LOG_D("artwork", "asked for the art of %zu Movies", movies.count);
    bs_library_movies_clear(&movies);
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
