/* Fakes for the six ports; see fakes.h. */
#include "fakes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/core.h"
#include "platform/platform.h"

/* ---- Clock -------------------------------------------------------------- */

static int64_t clock_monotonic(void *self) { return ((fake_clock *)self)->monotonic_ms; }
static int64_t clock_wall(void *self) { return ((fake_clock *)self)->wall_ms; }

void fake_clock_init(fake_clock *clock)
{
    *clock = (fake_clock){
        .port = {.self = clock, .monotonic_ms = clock_monotonic, .wall_ms = clock_wall},
        .monotonic_ms = 1000,
        .wall_ms = 1794182400000LL, /* 2026-11-09T00:00:00Z */
    };
}

void fake_clock_advance(fake_clock *clock, int64_t ms)
{
    clock->monotonic_ms += ms;
    clock->wall_ms += ms;
}

/* ---- Filesystem ------------------------------------------------------------ */

static int injected(const fake_fs *fs, const char *path)
{
    for (size_t i = 0; i < fs->failure_count; i++) {
        const char *p = fs->failures[i].path;
        size_t n = strlen(p);
        if (strncmp(path, p, n) == 0 && (path[n] == '\0' || path[n] == '/'))
            return fs->failures[i].error;
    }
    return 0;
}

#define DELEGATE(name, path, ...)                                                          \
    fake_fs *fs = self;                                                                    \
    int err = injected(fs, path);                                                          \
    return err ? err : fs->real->name(fs->real->self, __VA_ARGS__)

static int fs_stat(void *self, const char *path, bs_fs_stat *out) { DELEGATE(stat, path, path, out); }
static int fs_read_file(void *self, const char *path, char **data, size_t *len)
{
    DELEGATE(read_file, path, path, data, len);
}
static int fs_create_file(void *self, const char *path, const char *data, size_t len, unsigned mode)
{
    DELEGATE(create_file, path, path, data, len, mode);
}
static int fs_make_dirs(void *self, const char *path, unsigned mode) { DELEGATE(make_dirs, path, path, mode); }
static int fs_probe_writable_dir(void *self, const char *path) { DELEGATE(probe_writable_dir, path, path); }
static int fs_probe_readable(void *self, const char *path) { DELEGATE(probe_readable, path, path); }

static int fs_list_subdirs(void *self, const char *path, char ***names, size_t *count)
{
    DELEGATE(list_subdirs, path, path, names, count);
}

void fake_fs_init(fake_fs *fs)
{
    *fs = (fake_fs){
        .port =
            {
                .self = fs,
                .stat = fs_stat,
                .read_file = fs_read_file,
                .create_file = fs_create_file,
                .make_dirs = fs_make_dirs,
                .probe_writable_dir = fs_probe_writable_dir,
                .probe_readable = fs_probe_readable,
                .list_subdirs = fs_list_subdirs,
            },
        .real = bs_posix_fs(),
    };
}

void fake_fs_fail(fake_fs *fs, const char *path, int error)
{
    fs->failures = bs_xrealloc(fs->failures, (fs->failure_count + 1) * sizeof *fs->failures);
    fs->failures[fs->failure_count++] = (fake_fs_failure){.path = bs_xstrdup(path), .error = error};
}

void fake_fs_free(fake_fs *fs)
{
    for (size_t i = 0; i < fs->failure_count; i++)
        free(fs->failures[i].path);
    free(fs->failures);
    fs->failures = NULL;
    fs->failure_count = 0;
}

/* ---- HTTP ----------------------------------------------------------------- */

static bool route_matches(const char *pattern, const char *url)
{
    size_t n = strlen(pattern);
    if (n && pattern[n - 1] == '*')
        return strncmp(pattern, url, n - 1) == 0;
    return strcmp(pattern, url) == 0;
}

static void answer(fake_http *http, const bs_http_request *request, bs_http_response *out)
{
    http->calls = bs_xrealloc(http->calls, (http->call_count + 1) * sizeof *http->calls);
    http->calls[http->call_count++] = (fake_http_call){
        .url = bs_xstrdup(request->url),
        .api_key = request->api_key ? bs_xstrdup(request->api_key) : NULL,
    };
    *out = (bs_http_response){.outcome = BS_HTTP_OK, .status = 404, .body = bs_xstrdup("")};
    /* Later routes win, so a test can override an earlier answer. */
    for (size_t i = http->route_count; i-- > 0;) {
        const fake_http_route *r = &http->routes[i];
        if (!route_matches(r->url, request->url))
            continue;
        out->outcome = r->outcome;
        out->status = r->outcome == BS_HTTP_OK ? r->status : 0;
        free(out->body);
        out->body = bs_xstrdup(r->body);
        out->body_len = strlen(out->body);
        if (r->outcome != BS_HTTP_OK)
            out->error = bs_xstrdup(r->outcome == BS_HTTP_TIMEOUT ? "timed out" : "connection refused");
        break;
    }
}

static void http_get(void *self, const bs_http_request *request, bs_http_response *out) { answer(self, request, out); }

static void http_start(void *self, const bs_http_request *request, uint64_t id)
{
    fake_http *http = self;
    bs_http_response res;
    answer(http, request, &res);
    if (http->hold || !http->core || !*http->core) {
        http->held = bs_xrealloc(http->held, (http->held_count + 1) * sizeof *http->held);
        http->held[http->held_count++] = (fake_http_held){.id = id, .response = res};
        return;
    }
    bs_core_on_http_response(*http->core, id, &res);
    bs_http_response_clear(&res);
}

size_t fake_http_release(fake_http *http)
{
    size_t n = 0;
    while (http->held_count) {
        fake_http_held h = http->held[0];
        memmove(http->held, http->held + 1, --http->held_count * sizeof *http->held);
        if (http->core && *http->core)
            bs_core_on_http_response(*http->core, h.id, &h.response);
        bs_http_response_clear(&h.response);
        n++;
    }
    return n;
}

void fake_http_init(fake_http *http)
{
    *http = (fake_http){.port = {.self = http, .get = http_get, .start = http_start}};
}

static void add_route(fake_http *http, const char *url, bs_http_outcome outcome, long status, const char *body)
{
    http->routes = bs_xrealloc(http->routes, (http->route_count + 1) * sizeof *http->routes);
    http->routes[http->route_count++] = (fake_http_route){
        .url = bs_xstrdup(url),
        .outcome = outcome,
        .status = status,
        .body = bs_xstrdup(body),
    };
}

void fake_http_respond(fake_http *http, const char *url, long status, const char *body)
{
    add_route(http, url, BS_HTTP_OK, status, body);
}

void fake_http_fail(fake_http *http, const char *url, bs_http_outcome outcome) { add_route(http, url, outcome, 0, ""); }

void fake_http_free(fake_http *http)
{
    for (size_t i = 0; i < http->route_count; i++) {
        free(http->routes[i].url);
        free(http->routes[i].body);
    }
    for (size_t i = 0; i < http->call_count; i++) {
        free(http->calls[i].url);
        free(http->calls[i].api_key);
    }
    for (size_t i = 0; i < http->held_count; i++)
        bs_http_response_clear(&http->held[i].response);
    free(http->held);
    free(http->routes);
    free(http->calls);
    *http = (fake_http){0};
}

/* ---- Player ---------------------------------------------------------------- */

static void record(fake_player *p, char *command) { bs_ptr_list_push(&p->commands, command); }

static int player_load(void *self, const bs_player_load *load)
{
    fake_player *p = self;
    char options[32] = "";
    if (load->option_count)
        snprintf(options, sizeof options, " options=%zu", load->option_count);
    record(p, bs_xasprintf("load %s start=%g%s%s", load->path, load->start_s, load->paused ? " paused" : "", options));
    return p->load_result;
}
static void player_set_pause(void *self, bool paused) { record(self, bs_xasprintf("pause %s", paused ? "yes" : "no")); }
static void player_seek(void *self, double pos, bool exact)
{
    record(self, bs_xasprintf("seek %g %s", pos, exact ? "exact" : "keyframe"));
}
static void player_set_audio(void *self, int64_t id) { record(self, bs_xasprintf("aid %lld", (long long)id)); }
static void player_set_sub(void *self, int64_t id)
{
    record(self, id ? bs_xasprintf("sid %lld", (long long)id) : bs_xstrdup("sid no"));
}
static void player_stop(void *self) { record(self, bs_xstrdup("stop")); }
static void player_fps(void *self, double fps) { record(self, bs_xasprintf("display-fps-override %g", fps)); }

void fake_player_init(fake_player *player)
{
    *player = (fake_player){
        .port =
            {
                .self = player,
                .load = player_load,
                .set_pause = player_set_pause,
                .seek = player_seek,
                .set_audio_track = player_set_audio,
                .set_subtitle_track = player_set_sub,
                .stop = player_stop,
                .set_display_fps_override = player_fps,
            },
    };
}

void fake_player_free(fake_player *player) { bs_ptr_list_clear(&player->commands, free); }

size_t fake_player_count(const fake_player *player, const char *prefix)
{
    size_t n = 0;
    for (size_t i = 0; i < player->commands.count; i++)
        if (strncmp(player->commands.items[i], prefix, strlen(prefix)) == 0)
            n++;
    return n;
}

const char *fake_player_last(const fake_player *player, const char *prefix)
{
    for (size_t i = player->commands.count; i-- > 0;)
        if (strncmp(player->commands.items[i], prefix, strlen(prefix)) == 0)
            return player->commands.items[i];
    return NULL;
}

/* ---- Display Mode Switcher ---------------------------------------------- */

static bool display_current(void *self, bs_display_mode *out)
{
    fake_display *d = self;
    if (d->can_switch)
        *out = d->current;
    return d->can_switch;
}

static bool display_request(void *self, const bs_display_mode *mode)
{
    fake_display *d = self;
    if (!d->can_switch)
        return false;
    d->requests = bs_xrealloc(d->requests, (d->request_count + 1) * sizeof *d->requests);
    d->requests[d->request_count++] = *mode;
    return true;
}

void fake_display_init(fake_display *display)
{
    *display = (fake_display){
        .port = {.self = display, .current_mode = display_current, .request_mode = display_request},
        .can_switch = true,
        .current = {.width = 3840, .height = 2160, .refresh_hz = 60.0},
    };
}

void fake_display_free(fake_display *display)
{
    free(display->requests);
    display->requests = NULL;
    display->request_count = 0;
}

/* ---- Artwork Pipeline ----------------------------------------------------------- */

static const char *role_name(bs_artwork_role role)
{
    switch (role) {
    case BS_ARTWORK_POSTER: return "poster";
    case BS_ARTWORK_FANART: return "fanart";
    case BS_ARTWORK_CLEARLOGO: return "clearlogo";
    case BS_ARTWORK_TITLE_CARD: return "title";
    }
    return "?";
}

static void artwork_request(void *self, const bs_artwork_job *job)
{
    fake_artwork *a = self;
    char *what = job->role == BS_ARTWORK_TITLE_CARD ? bs_xasprintf("\"%s\" %d", job->title, job->year)
                                                    : bs_xasprintf("%s key=%s", job->url, job->api_key);
    bs_ptr_list_push(&a->calls, bs_xasprintf("request %s %s %s%s", role_name(job->role), job->handle, what,
                                             job->backdrop_fallback ? " backdrop" : ""));
    free(what);
}

static void artwork_forget(void *self, const char *handle)
{
    bs_ptr_list_push(&((fake_artwork *)self)->calls, bs_xasprintf("forget %s", handle));
}

static void artwork_paused(void *self, bool paused)
{
    bs_ptr_list_push(&((fake_artwork *)self)->calls, bs_xasprintf("paused %s", paused ? "yes" : "no"));
}

void fake_artwork_init(fake_artwork *artwork)
{
    *artwork = (fake_artwork){
        .port = {.self = artwork, .request = artwork_request, .forget = artwork_forget, .set_paused = artwork_paused},
    };
}

void fake_artwork_free(fake_artwork *artwork) { bs_ptr_list_clear(&artwork->calls, free); }
void fake_artwork_reset(fake_artwork *artwork) { bs_ptr_list_clear(&artwork->calls, free); }

size_t fake_artwork_count(const fake_artwork *artwork, const char *prefix)
{
    size_t n = 0;
    for (size_t i = 0; i < artwork->calls.count; i++)
        if (strncmp(artwork->calls.items[i], prefix, strlen(prefix)) == 0)
            n++;
    return n;
}

bool fake_artwork_has(const fake_artwork *artwork, const char *call)
{
    for (size_t i = 0; i < artwork->calls.count; i++)
        if (strcmp(artwork->calls.items[i], call) == 0)
            return true;
    return false;
}

/* ---- Canned Radarr /movie responses ------------------------------------- */

static char *lowered(const char *s)
{
    char *out = bs_xstrdup(s);
    for (char *p = out; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p = (char)(*p - 'A' + 'a');
    return out;
}

char *fake_radarr_movies_json(const fake_movie *movies, size_t count)
{
    char *json = bs_xstrdup("[");
    for (size_t i = 0; i < count; i++) {
        const fake_movie *m = &movies[i];
        long long id = m->id ? m->id : (long long)i + 1;
        char *sort = m->sort_title ? bs_xstrdup(m->sort_title) : lowered(m->title);
        char *file = m->file ? bs_xasprintf(",\"movieFile\":{\"id\":%lld,\"movieId\":%lld,\"path\":\"%s\","
                                            "\"size\":%lld,\"dateAdded\":\"%s\"}",
                                            id * 10, id, m->file, m->size, m->date_added ? m->date_added : "")
                              : bs_xstrdup("");
        char *images = bs_xstrdup("");
        const char *types[] = {"poster", "fanart", "clearlogo"};
        const char *tokens[] = {m->no_poster ? NULL : m->poster ? m->poster : "1", m->fanart, m->clearlogo};
        for (int t = 0; t < 3; t++) {
            if (!tokens[t])
                continue;
            char *more = bs_xasprintf("%s%s{\"coverType\":\"%s\",\"url\":\"/MediaCover/%lld/%s.%s?lastWrite=%s\"}",
                                      images, images[0] ? "," : "", types[t], id, types[t], t == 2 ? "png" : "jpg",
                                      tokens[t]);
            free(images);
            images = more;
        }
        char *imdb = m->imdb ? bs_xasprintf(",\"imdbId\":\"%s\"", m->imdb) : bs_xstrdup("");
        char *item = bs_xasprintf(
            "%s{\"id\":%lld,\"title\":\"%s\",\"sortTitle\":\"%s\",\"year\":%d,\"tmdbId\":%lld%s,"
            "\"hasFile\":%s,\"monitored\":true,\"runtime\":120,\"genres\":[\"Drama\"],"
            "\"images\":[%s]%s}",
            i ? "," : "", id, m->title, sort, m->year, m->tmdb, imdb, m->file ? "true" : "false", images, file);
        char *joined = bs_xasprintf("%s%s", json, item);
        free(json);
        json = joined;
        free(item);
        free(images);
        free(imdb);
        free(file);
        free(sort);
    }
    char *done = bs_xasprintf("%s]", json);
    free(json);
    return done;
}

void fake_radarr_serve_movies(fake_http *http, const fake_movie *movies, size_t count)
{
    char *json = fake_radarr_movies_json(movies, count);
    fake_http_respond(http, FAKE_RADARR_MOVIES_URL, 200, json);
    free(json);
}
