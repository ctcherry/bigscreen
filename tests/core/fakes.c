/* Fakes for the six ports; see fakes.h. */
#include "fakes.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/core.h"
#include "core/fs_errors.h"
#include "harness_os.h"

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

static bool under(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

/* A synchronous call on `path`: counted against the share rule outside a
 * probe; inside one, stat and list_subdirs count as the ladder's
 * follow-ups (`followup`). */
static void count_call(fake_fs *fs, const char *path, bool followup)
{
    if (fs->in_probe) {
        if (followup)
            fs->classify_followups++;
        return;
    }
    for (size_t i = 0; i < fs->share_count; i++)
        if (under(path, fs->shares[i])) {
            fs->share_sync_calls++;
            return;
        }
    for (size_t i = 0; i < fs->hung_count; i++)
        if (under(path, fs->hung[i])) {
            fs->share_sync_calls++;
            return;
        }
}

/* Where `path` is on the real disk (see fake_fs_windows). Free it. */
static char *real_path(const fake_fs *fs, const char *path)
{
    if (!fs->windows_root || !bs_path_is_absolute(BS_PATH_WINDOWS, path))
        return bs_xstrdup(path);
    if (path[1] == ':')
        return bs_xasprintf("%s/%c/%s", fs->windows_root, path[0], path + 3);
    return bs_xasprintf("%s/UNC/%s", fs->windows_root, path + 2);
}

#define DELEGATE(name, path, ...)                                                          \
    fake_fs *fs = self;                                                                    \
    int err = injected(fs, path);                                                          \
    if (err)                                                                               \
        return err;                                                                        \
    char *real = real_path(fs, path);                                                      \
    err = fs->real->name(fs->real->self, __VA_ARGS__);                                     \
    free(real);                                                                            \
    return err

static int real_stat(fake_fs *fs, const char *path, bs_fs_stat *out)
{
    int err = injected(fs, path);
    if (err)
        return err;
    char *real = real_path(fs, path);
    err = fs->real->stat(fs->real->self, real, out);
    free(real);
    return err;
}

static int fs_stat(void *self, const char *path, bs_fs_stat *out)
{
    fake_fs *fs = self;
    count_call(fs, path, true);
    int err = real_stat(fs, path, out);
    for (size_t i = 0; !err && i < fs->readable_count; i++)
        if (strcmp(path, fs->readable[i]) == 0)
            out->others_can_read = true;
    return err;
}
static int fs_read_file(void *self, const char *path, char **data, size_t *len)
{
    count_call(self, path, false);
    DELEGATE(read_file, path, real, data, len);
}
static int fs_create_file(void *self, const char *path, const char *data, size_t len, unsigned mode)
{
    DELEGATE(create_file, path, real, data, len, mode);
}
static int fs_make_dirs(void *self, const char *path, unsigned mode) { DELEGATE(make_dirs, path, real, mode); }
static int fs_probe_writable_dir(void *self, const char *path) { DELEGATE(probe_writable_dir, path, real); }
static int fs_probe_readable(void *self, const char *path)
{
    count_call(self, path, false);
    DELEGATE(probe_readable, path, real);
}

static int fs_list_subdirs(void *self, const char *path, char ***names, size_t *count)
{
    count_call(self, path, true);
    DELEGATE(list_subdirs, path, real, names, count);
}

/* The fake's probe thread: the core's ladder over this fake's members, as
 * the paths stand now (injected failures included). */
bs_fs_probe_result fake_fs_classify(fake_fs *fs, const char *path, const char *share_root)
{
    fs->in_probe = true;
    bs_fs_probe_result r = bs_fs_probe_classify(&fs->port, path, share_root);
    fs->in_probe = false;
    return r;
}

/* The asynchronous probe: classified at once and answered inside
 * probe_start by default; with `hold` set (or no core yet) the answers
 * wait for fake_fs_release, as they were when asked. A probe on a hung
 * path is classified at release instead. */
static void fs_probe_start(void *self, const char *path, const char *share_root, uint64_t id)
{
    fake_fs *fs = self;
    fs->probes = bs_xrealloc(fs->probes, (fs->probe_count + 1) * sizeof *fs->probes);
    fs->probes[fs->probe_count++] = bs_xstrdup(path);
    for (size_t i = 0; i < fs->hung_count; i++) {
        if (under(path, fs->hung[i])) {
            fs->held = bs_xrealloc(fs->held, (fs->held_count + 1) * sizeof *fs->held);
            fs->held[fs->held_count++] = (fake_fs_held){
                .id = id, .path = bs_xstrdup(path), .share_root = share_root ? bs_xstrdup(share_root) : NULL};
            return;
        }
    }
    bs_fs_probe_result r = fake_fs_classify(fs, path, share_root);
    if (fs->hold || !fs->core || !*fs->core) {
        fs->held = bs_xrealloc(fs->held, (fs->held_count + 1) * sizeof *fs->held);
        fs->held[fs->held_count++] = (fake_fs_held){.id = id, .result = r};
        return;
    }
    bs_core_on_fs_result(*fs->core, id, &r);
}

size_t fake_fs_release(fake_fs *fs)
{
    size_t n = 0;
    while (fs->held_count) {
        fake_fs_held h = fs->held[0];
        memmove(fs->held, fs->held + 1, --fs->held_count * sizeof *fs->held);
        if (h.path) {
            h.result = fake_fs_classify(fs, h.path, h.share_root);
            free(h.path);
            free(h.share_root);
        }
        if (fs->core && *fs->core)
            bs_core_on_fs_result(*fs->core, h.id, &h.result);
        n++;
    }
    return n;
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
                .probe_start = fs_probe_start,
            },
        .real = harness_os_real_fs(),
    };
}

void fake_fs_windows(fake_fs *fs, const char *dir)
{
    free(fs->windows_root);
    fs->windows_root = bs_xstrdup(dir);
    fs->port.path_style = BS_PATH_WINDOWS;
}

void fake_fs_fail(fake_fs *fs, const char *path, int error)
{
    fs->failures = bs_xrealloc(fs->failures, (fs->failure_count + 1) * sizeof *fs->failures);
    fs->failures[fs->failure_count++] = (fake_fs_failure){.path = bs_xstrdup(path), .error = error};
}

void fake_fs_readable_by_others(fake_fs *fs, const char *path)
{
    fs->readable = bs_xrealloc(fs->readable, (fs->readable_count + 1) * sizeof *fs->readable);
    fs->readable[fs->readable_count++] = bs_xstrdup(path);
}

void fake_fs_share(fake_fs *fs, const char *root)
{
    fs->shares = bs_xrealloc(fs->shares, (fs->share_count + 1) * sizeof *fs->shares);
    fs->shares[fs->share_count++] = bs_xstrdup(root);
}

void fake_fs_hang(fake_fs *fs, const char *path)
{
    fs->hung = bs_xrealloc(fs->hung, (fs->hung_count + 1) * sizeof *fs->hung);
    fs->hung[fs->hung_count++] = bs_xstrdup(path);
}

void fake_fs_unhang(fake_fs *fs)
{
    for (size_t i = 0; i < fs->hung_count; i++)
        free(fs->hung[i]);
    fs->hung_count = 0;
}

void fake_fs_free(fake_fs *fs)
{
    for (size_t i = 0; i < fs->failure_count; i++)
        free(fs->failures[i].path);
    free(fs->failures);
    fs->failures = NULL;
    fs->failure_count = 0;
    for (size_t i = 0; i < fs->probe_count; i++)
        free(fs->probes[i]);
    free(fs->probes);
    for (size_t i = 0; i < fs->held_count; i++) {
        free(fs->held[i].path);
        free(fs->held[i].share_root);
    }
    free(fs->held);
    for (size_t i = 0; i < fs->hung_count; i++)
        free(fs->hung[i]);
    free(fs->hung);
    fs->hung = NULL;
    fs->hung_count = 0;
    for (size_t i = 0; i < fs->share_count; i++)
        free(fs->shares[i]);
    free(fs->shares);
    fs->shares = NULL;
    fs->share_count = 0;
    free(fs->windows_root);
    fs->windows_root = NULL;
    for (size_t i = 0; i < fs->readable_count; i++)
        free(fs->readable[i]);
    free(fs->readable);
    fs->readable = NULL;
    fs->readable_count = 0;
    fs->probes = NULL;
    fs->probe_count = 0;
    fs->held = NULL;
    fs->held_count = 0;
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
        http->held[http->held_count++] = (fake_http_held){.id = id, .url = bs_xstrdup(request->url), .response = res};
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
        free(h.url);
        n++;
    }
    return n;
}

bool fake_http_release_one(fake_http *http, const char *prefix)
{
    for (size_t i = 0; i < http->held_count; i++) {
        if (strncmp(http->held[i].url, prefix, strlen(prefix)) != 0)
            continue;
        fake_http_held h = http->held[i];
        memmove(http->held + i, http->held + i + 1, (--http->held_count - i) * sizeof *http->held);
        if (http->core && *http->core)
            bs_core_on_http_response(*http->core, h.id, &h.response);
        bs_http_response_clear(&h.response);
        free(h.url);
        return true;
    }
    return false;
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
    for (size_t i = 0; i < http->held_count; i++) {
        bs_http_response_clear(&http->held[i].response);
        free(http->held[i].url);
    }
    free(http->held);
    free(http->routes);
    free(http->calls);
    *http = (fake_http){0};
}

/* ---- Player ---------------------------------------------------------------- */

static void record(fake_player *p, char *command)
{
    bs_ptr_list_push(&p->commands, command);
    if (p->order)
        bs_ptr_list_push(p->order, bs_xasprintf("player %s", command));
}

static int player_load(void *self, const bs_player_load *load)
{
    fake_player *p = self;
    char options[32] = "";
    if (load->option_count)
        snprintf(options, sizeof options, " options=%zu", load->option_count);
    record(p, bs_xasprintf("load %s start=%g%s%s%s", load->path, load->start_s, load->paused ? " paused" : "", options,
                           load->hdr_allowed ? "" : " hdr-off"));
    p->cache_mb = load->cache_mb;
    p->last_load_id = load->id;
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
static void player_hdr(void *self, bool allowed) { record(self, bs_xasprintf("hdr %s", allowed ? "on" : "off")); }
void fake_player_release_audio(void *self) { record(self, bs_xstrdup("release audio")); }
void fake_player_request_stats(void *self) { record(self, bs_xstrdup("stats")); }

void fake_player_init(fake_player *player)
{
    *player = (fake_player){
        .cache_mb = -1,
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
                .set_hdr_allowed = player_hdr,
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

static void display_record(fake_display *d, char *call)
{
    bs_ptr_list_push(&d->calls, call);
    if (d->order)
        bs_ptr_list_push(d->order, bs_xasprintf("display %s", call));
}

static bool display_current(void *self, bs_display_mode *out)
{
    fake_display *d = self;
    if (d->can_switch && !d->gone)
        *out = d->current;
    return d->can_switch && !d->gone;
}

static bool display_ask(fake_display *d, const char *verb, const bs_display_mode *mode)
{
    if (!d->can_switch || d->refuse || d->gone)
        return false;
    for (size_t i = 0; verb[0] == 's' && i < d->no_mode_count; i++) {
        if (fabs(mode->refresh_hz - d->no_mode_hz[i]) <= d->no_mode_hz[i] * 0.0005) {
            display_record(d, bs_xasprintf("refused switch %dx%d@%.5g", mode->width, mode->height, mode->refresh_hz));
            return false;
        }
    }
    display_record(d, bs_xasprintf("%s %dx%d@%.5g%s", verb, mode->width, mode->height, mode->refresh_hz,
                                   mode->hdr == BS_DISPLAY_HDR_ON    ? " hdr on"
                                   : mode->hdr == BS_DISPLAY_HDR_OFF ? " hdr off"
                                                                     : ""));
    d->last = *mode;
    d->unanswered++;
    d->last_restore = verb[0] == 'r';
    d->last_wrote = false;
    if (!d->last_restore && !d->marker) {
        d->marker = true;
        d->marker_mode = d->current;
        d->last_wrote = true;
    }
    return true;
}

static bool display_request(void *self, const bs_display_mode *mode) { return display_ask(self, "switch", mode); }
static bool display_restore(void *self, const bs_display_mode *mode) { return display_ask(self, "restore", mode); }

static void display_forget(void *self)
{
    fake_display *d = self;
    display_record(d, bs_xstrdup("forget"));
    d->unanswered = 0; /* the request in flight is dropped, as the adapter drops it */
}

static bool display_backstop(void *self, bs_display_mode *from, bs_display_mode *to)
{
    fake_display *d = self;
    if (!d->marker || d->gone) {
        display_record(d, bs_xstrdup("backstop none"));
        return false;
    }
    d->marker = false;
    const bs_display_mode *m = &d->marker_mode;
    if (d->current.width == m->width && d->current.height == m->height && d->current.refresh_hz == m->refresh_hz) {
        display_record(d, bs_xstrdup("backstop already"));
        return false;
    }
    display_record(d, bs_xasprintf("backstop restore %dx%d@%.5g", m->width, m->height, m->refresh_hz));
    *from = d->current;
    *to = *m;
    d->current = *m;
    return true;
}
void fake_display_init(fake_display *display)
{
    *display = (fake_display){
        .port = {.self = display,
                 .current_mode = display_current,
                 .request_mode = display_request,
                 .restore_mode = display_restore,
                 .forget = display_forget,
                 .backstop = display_backstop},
        .can_switch = true,
        .current = {.width = 3840, .height = 2160, .refresh_hz = 60.0},
        .name = "HDMI-A-1",
    };
}

void fake_display_free(fake_display *display) { bs_ptr_list_clear(&display->calls, free); }

size_t fake_display_count(const fake_display *display, const char *prefix)
{
    size_t n = 0;
    for (size_t i = 0; i < display->calls.count; i++)
        n += strncmp(display->calls.items[i], prefix, strlen(prefix)) == 0;
    return n;
}

const char *fake_display_last(const fake_display *display)
{
    return display->calls.count ? display->calls.items[display->calls.count - 1] : NULL;
}

void fake_display_answer(fake_display *display, bs_core *core, bool applied)
{
    if (!display->unanswered)
        return;
    display->unanswered--;
    if (applied) {
        bs_display_hdr hdr = display->last.hdr ? display->last.hdr : display->current.hdr;
        bool capable = display->current.hdr_capable;
        display->current = display->last;
        display->current.hdr = hdr; /* KEEP leaves it */
        display->current.hdr_capable = capable;
    }
    /* The marker as the adapter keeps it: gone once a restore applied, or
     * when a failed switch wrote it. */
    if ((applied && display->last_restore) || (!applied && display->last_wrote))
        display->marker = false;
    bs_core_on_display_result(core, applied);
}

void fake_display_gone(fake_display *display, bs_core *core)
{
    display->gone = true;
    bs_core_on_display_gone(core, display->name);
}

void fake_display_back(fake_display *display, bs_core *core, const bs_display_mode *mode)
{
    display->gone = false;
    if (mode)
        display->current = *mode;
    bs_core_on_display_back(core, display->name);
}

void fake_display_mode_changed(fake_display *display, bs_core *core, const bs_display_mode *mode)
{
    display->current = *mode;
    bs_core_on_display_mode_changed(core, display->name, mode);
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

static void artwork_keep_only(void *self, const char *const *handles, size_t count)
{
    fake_artwork *a = self;
    a->keep_calls++;
    bs_ptr_list_clear(&a->kept, free);
    for (size_t i = 0; i < count; i++)
        bs_ptr_list_push(&a->kept, bs_xstrdup(handles[i]));
}

void fake_artwork_init(fake_artwork *artwork)
{
    *artwork = (fake_artwork){
        .port = {.self = artwork,
                 .request = artwork_request,
                 .forget = artwork_forget,
                 .set_paused = artwork_paused,
                 .keep_only = artwork_keep_only},
    };
}

void fake_artwork_free(fake_artwork *artwork)
{
    bs_ptr_list_clear(&artwork->calls, free);
    bs_ptr_list_clear(&artwork->kept, free);
}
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

/* `,"originalTitle":"..","alternateTitles":[{"sourceType":"tmdb","title":".."},...]` or "". */
static char *original_and_alternates_json(const char *original, const char *const *alternates)
{
    char *json = bs_xstrdup("");
    if (original) {
        char *more = bs_xasprintf(",\"originalTitle\":\"%s\"", original);
        free(json);
        json = more;
    }
    if (alternates) {
        char *list = bs_xstrdup("");
        for (size_t i = 0; alternates[i]; i++) {
            char *more = bs_xasprintf("%s%s{\"sourceType\":\"tmdb\",\"title\":\"%s\"}", list, i ? "," : "",
                                      alternates[i]);
            free(list);
            list = more;
        }
        char *more = bs_xasprintf("%s,\"alternateTitles\":[%s]", json, list);
        free(list);
        free(json);
        json = more;
    }
    return json;
}

char *fake_radarr_movies_json(const fake_movie *movies, size_t count)
{
    char *json = bs_xstrdup("[");
    for (size_t i = 0; i < count; i++) {
        const fake_movie *m = &movies[i];
        long long id = m->id ? m->id : (long long)i + 1;
        char *sort = m->sort_title ? bs_xstrdup(m->sort_title) : lowered(m->title);
        char media[1024] = "", range[96] = "";
        if (m->dynamic_range)
            snprintf(range, sizeof range, ",\"videoDynamicRangeType\":\"%s\"", m->dynamic_range);
        if (m->fps > 0)
            snprintf(media, sizeof media, ",\"mediaInfo\":{\"videoCodec\":\"x265\",\"videoFps\":%g%s}", m->fps,
                     range);
        if (m->media_info)
            snprintf(media, sizeof media, ",\"mediaInfo\":%s", m->media_info);
        char *file = m->file ? bs_xasprintf(",\"movieFile\":{\"id\":%lld,\"movieId\":%lld,\"path\":\"%s\","
                                            "\"size\":%lld,\"dateAdded\":\"%s\"%s}",
                                            id * 10, id, m->file, m->size, m->date_added ? m->date_added : "", media)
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
        char *names = original_and_alternates_json(m->original_title, m->alternates);
        char *rating = m->rating > 0 ? bs_xasprintf(",\"ratings\":{\"imdb\":{\"value\":%g}}", m->rating)
                                     : bs_xstrdup("");
        char *item = bs_xasprintf(
            "%s{\"id\":%lld,\"title\":\"%s\",\"sortTitle\":\"%s\",\"year\":%d,\"tmdbId\":%lld%s%s,"
            "\"hasFile\":%s,\"monitored\":true,\"runtime\":120,\"genres\":[\"Drama\"],"
            "\"images\":[%s]%s%s}",
            i ? "," : "", id, m->title, sort, m->year, m->tmdb, imdb, names, m->file ? "true" : "false", images,
            rating, file);
        free(names);
        free(rating);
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

size_t fake_http_calls_to(const fake_http *http, const char *prefix)
{
    size_t n = 0;
    for (size_t i = 0; i < http->call_count; i++)
        n += strncmp(http->calls[i].url, prefix, strlen(prefix)) == 0;
    return n;
}

size_t fake_http_held_to(const fake_http *http, const char *prefix)
{
    size_t n = 0;
    for (size_t i = 0; i < http->held_count; i++)
        n += strncmp(http->held[i].url, prefix, strlen(prefix)) == 0;
    return n;
}

/* ---- Canned Sonarr responses ---------------------------------------------- */

/* Appends a formatted piece to *json. */
static void appendf(char **json, const char *fmt, ...) BS_PRINTF(2, 3);
static void appendf(char **json, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *piece = bs_xvasprintf(fmt, ap);
    va_end(ap);
    char *joined = bs_xasprintf("%s%s", *json, piece);
    free(*json);
    free(piece);
    *json = joined;
}

static long long series_id_of(const fake_series *s, size_t index) { return s->id ? s->id : (long long)index + 1; }

char *fake_sonarr_series_json(const fake_series *series, size_t count)
{
    char *json = bs_xstrdup("[");
    for (size_t i = 0; i < count; i++) {
        const fake_series *s = &series[i];
        long long id = series_id_of(s, i);
        char *sort = s->sort_title ? bs_xstrdup(s->sort_title) : lowered(s->title);
        char *alt_json = original_and_alternates_json(NULL, s->alternates);
        int files = 0, max_season = 0;
        for (size_t e = 0; e < s->episode_count; e++) {
            files += s->episodes[e].file != 0;
            if (s->episodes[e].season > max_season)
                max_season = s->episodes[e].season;
        }
        appendf(&json,
                "%s{\"id\":%lld,\"title\":\"%s\",\"sortTitle\":\"%s\",\"year\":%d,\"tvdbId\":%lld,"
                "\"overview\":\"About %s.\",\"runtime\":45,\"certification\":\"TV-14\",\"genres\":[\"Drama\"],"
                "\"network\":\"Fake TV\",\"status\":\"continuing\",\"monitored\":true,"
                "\"ratings\":{\"votes\":10,\"value\":%g}%s,\"images\":[",
                i ? "," : "", id, s->title, sort, s->year, s->tvdb, s->title, s->rating > 0 ? s->rating : 8.1, alt_json);
        free(alt_json);
        const char *types[] = {"poster", "fanart", "clearlogo"};
        const char *tokens[] = {s->no_poster ? NULL : s->poster ? s->poster : "1", s->fanart, s->clearlogo};
        bool first = true;
        for (int t = 0; t < 3; t++) {
            if (!tokens[t])
                continue;
            appendf(&json, "%s{\"coverType\":\"%s\",\"url\":\"/MediaCover/%lld/%s.%s?lastWrite=%s\"}",
                    first ? "" : ",", types[t], id, types[t], t == 2 ? "png" : "jpg", tokens[t]);
            first = false;
        }
        appendf(&json, "],\"path\":\"");
        if (s->path)
            appendf(&json, "%s", s->path);
        else
            appendf(&json, "/tv/%s", s->title);
        appendf(&json,
                "\",\"statistics\":{\"seasonCount\":%d,\"episodeFileCount\":%d,\"episodeCount\":%zu,"
                "\"totalEpisodeCount\":%zu,\"sizeOnDisk\":%d,\"extra\":\"%s\"},\"seasons\":[",
                max_season, files, s->episode_count, s->episode_count, files * 1000, s->stats ? s->stats : "");
        for (int season = 0; season <= max_season; season++) {
            int season_files = 0;
            for (size_t e = 0; e < s->episode_count; e++)
                season_files += s->episodes[e].season == season && s->episodes[e].file;
            appendf(&json, "%s{\"seasonNumber\":%d,\"monitored\":true,\"statistics\":{\"episodeFileCount\":%d}}",
                    season ? "," : "", season, season_files);
        }
        appendf(&json, "]}");
        free(sort);
    }
    appendf(&json, "]");
    return json;
}

char *fake_sonarr_episodes_json(const fake_series *series, size_t index)
{
    const fake_series *s = &series[index];
    long long id = series_id_of(s, index);
    char *json = bs_xstrdup("[");
    for (size_t i = 0; i < s->episode_count; i++) {
        const fake_episode *e = &s->episodes[i];
        char air[64] = "";
        if (e->air)
            snprintf(air, sizeof air, ",\"airDate\":\"%.10s\",\"airDateUtc\":\"%s\"", e->air, e->air);
        appendf(&json,
                "%s{\"seriesId\":%lld,\"tvdbId\":%lld,\"episodeFileId\":%lld,\"seasonNumber\":%d,"
                "\"episodeNumber\":%d,\"title\":\"",
                i ? "," : "", id, e->tvdb, e->file, e->season, e->number);
        if (e->title)
            appendf(&json, "%s", e->title);
        else
            appendf(&json, "Episode %d", e->number);
        appendf(&json, "\"%s,\"runtime\":%d,\"hasFile\":%s,\"monitored\":true,\"id\":%lld", air,
                e->runtime ? e->runtime : 45, e->file ? "true" : "false", id * 10000 + (long long)i + 1);
        if (s->overviews && s->overviews[i])
            appendf(&json, ",\"overview\":\"%s\"", s->overviews[i]);
        if (e->file) {
            appendf(&json, ",\"episodeFile\":{\"id\":%lld,\"seriesId\":%lld,\"seasonNumber\":%d,\"path\":\"", e->file,
                    id, e->season);
            if (s->file_paths && s->file_paths[i])
                appendf(&json, "%s", s->file_paths[i]);
            else
                appendf(&json, "/tv/%s/S%02dE%02d.mkv", s->title, e->season, e->number);
            appendf(&json, "\",\"size\":%lld,\"dateAdded\":\"%s\"", s->sizes && s->sizes[i] ? s->sizes[i] : 1000,
                    e->date_added ? e->date_added : "2026-01-01T00:00:00Z");
        }
        if (e->file && s->media_infos && s->media_infos[i]) {
            appendf(&json, ",\"mediaInfo\":%s", s->media_infos[i]);
        } else if (e->file && s->fps > 0) {
            appendf(&json, ",\"mediaInfo\":{\"videoCodec\":\"x265\",\"videoFps\":%g", s->fps);
            if (s->dynamic_ranges && s->dynamic_ranges[i])
                appendf(&json, ",\"videoDynamicRangeType\":\"%s\"", s->dynamic_ranges[i]);
            appendf(&json, "}");
        }
        if (e->file)
            appendf(&json, "}");
        appendf(&json, "}");
    }
    appendf(&json, "]");
    return json;
}

char *fake_sonarr_episodes_url(long long series_id)
{
    return bs_xasprintf(FAKE_SONARR_EPISODES_URL "seriesId=%lld&includeEpisodeFile=true", series_id);
}

void fake_sonarr_serve(fake_http *http, const fake_series *series, size_t count)
{
    char *json = fake_sonarr_series_json(series, count);
    fake_http_respond(http, FAKE_SONARR_SERIES_URL, 200, json);
    free(json);
    for (size_t i = 0; i < count; i++) {
        char *url = fake_sonarr_episodes_url(series_id_of(&series[i], i));
        char *body = fake_sonarr_episodes_json(series, i);
        fake_http_respond(http, url, 200, body);
        free(body);
        free(url);
    }
}
