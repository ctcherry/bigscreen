#include "core/core.h"

#include <stdlib.h>
#include <string.h>

#include "core/artwork.h"
#include "core/catalog_sync.h"
#include "core/core_internal.h"
#include "core/library.h"
#include "core/log.h"
#include "core/menu.h"
#include "core/playback.h"
#include "core/rail.h"
#include "core/screens/screen.h"
#include "core/store/db.h"
#include "core/store/state.h"
#include "core/tunables.h"
#include "core/util.h"

struct bs_core {
    const bs_config *config;
    const bs_ports *ports;
    sqlite3 *catalog; /* catalog.db, with state.db attached as "state" */
    sqlite3 *state;   /* state.db on its own */

    bs_screen *screens; /* the stack, bottom first */
    size_t screen_count;
    size_t screen_cap;

    bs_rail rail;
    bool quit_requested;
    /* Section roots set aside by bs_core_switch_section, so a section keeps
     * its state (grid position, Search query) while bigscreen runs. */
    bs_screen parked[BS_SCREEN_KIND_COUNT];
    bool is_parked[BS_SCREEN_KIND_COUNT];

    bs_screen_model model;
    bool model_dirty;
    uint64_t model_revision; /* survives bs_model_clear */

    int64_t light_sync_due_ms; /* monotonic; -1 = not scheduled */
    uint64_t next_request_id;  /* for the HTTP port's start */
    uint64_t light_sync_request; /* the /movie request in flight; 0 = none */

    bs_playback *playback; /* the Playback Controller (playback.c) */

    /* The Sonarr light sync (ticket 08): the /series request, then one
     * request per Series whose Episodes are wanted, with the consecutive
     * ids sonarr_episodes_base .. + sonarr_episodes_count - 1. */
    uint64_t sonarr_series_request; /* 0 = none */
    bs_sonarr_sync *sonarr_sync;    /* waiting for Episode answers; NULL = none */
    uint64_t sonarr_episodes_base;
    size_t sonarr_episodes_count;
    size_t sonarr_episodes_answered;
    int64_t sonarr_parse_ms; /* core-thread time spent parsing this sync's answers */
};

/* ---- Stores --------------------------------------------------------------- */

static sqlite3 *open_store(const bs_core_init *init, const char *dir, const char *label, const char *path,
                           const bs_migration *migrations, size_t count, bs_diags *diags)
{
    const bs_fs_port *fs = init->ports->fs;
    int err = fs->make_dirs(fs->self, dir, 0700);
    if (err) {
        bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't create its %s folder %s (%s). Check that folder's permissions.",
                     label, dir, strerror(err));
        return NULL;
    }
    char *error = NULL;
    sqlite3 *db = bs_db_open(path, migrations, count, &error);
    if (!db) {
        bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't open %s: %s.", path, error);
        free(error);
    }
    return db;
}

static bool open_stores(bs_core *core, const bs_core_init *init, bs_diags *diags)
{
    char *catalog_path = bs_dirs_catalog_db(init->dirs);
    char *state_path = bs_dirs_state_db(init->dirs);
    core->state = open_store(init, init->dirs->data, "data", state_path, bs_state_migrations,
                             bs_state_migration_count, diags);
    core->catalog = open_store(init, init->dirs->cache, "cache", catalog_path, bs_catalog_migrations,
                               bs_catalog_migration_count, diags);
    bool ok = core->catalog && core->state;
    if (ok) {
        char *error = NULL;
        ok = bs_db_attach(core->catalog, state_path, "state", &error);
        if (!ok) {
            bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't open %s: %s.", state_path, error);
            free(error);
        }
    }
    free(catalog_path);
    free(state_path);
    return ok;
}

/* ---- Screen stack --------------------------------------------------------- */

static const bs_screen_ops *ops_of(const bs_screen *screen) { return bs_screen_table[screen->kind]; }

static bs_screen *top_screen(bs_core *core)
{
    return core->screen_count ? &core->screens[core->screen_count - 1] : NULL;
}

static void push_screen(bs_core *core, bs_screen_kind kind, const void *params);
static void pop_screen(bs_core *core);

void bs_core_push_screen(bs_core *core, bs_screen_kind kind, const void *params) { push_screen(core, kind, params); }
void bs_core_pop_screen(bs_core *core) { pop_screen(core); }
size_t bs_core_screen_depth(const bs_core *core) { return core->screen_count; }
bs_screen_kind bs_core_top_kind(const bs_core *core) { return core->screens[core->screen_count - 1].kind; }

bool bs_core_overlay_on_top(const bs_core *core)
{
    return core->screen_count && ops_of(&core->screens[core->screen_count - 1])->overlay;
}

void bs_core_request_quit(bs_core *core)
{
    core->quit_requested = true;
    core->model_dirty = true;
}

static void push_screen(bs_core *core, bs_screen_kind kind, const void *params)
{
    if (core->screen_count == core->screen_cap) {
        core->screen_cap = core->screen_cap ? core->screen_cap * 2 : 8;
        core->screens = bs_xrealloc(core->screens, core->screen_cap * sizeof *core->screens);
    }
    bs_screen *screen = &core->screens[core->screen_count++];
    *screen = (bs_screen){.kind = kind};
    if (ops_of(screen)->enter)
        ops_of(screen)->enter(core, screen, params);
    core->model_dirty = true;
}

static void pop_screen(bs_core *core)
{
    if (!core->screen_count)
        return;
    bs_screen *screen = &core->screens[--core->screen_count];
    if (ops_of(screen)->leave)
        ops_of(screen)->leave(core, screen);
    core->model_dirty = true;
}

static void pop_all_screens(bs_core *core)
{
    while (core->screen_count) {
        bs_screen *screen = &core->screens[--core->screen_count];
        if (ops_of(screen)->leave)
            ops_of(screen)->leave(core, screen);
    }
}

void bs_core_switch_section(bs_core *core, bs_screen_kind kind)
{
    while (core->screen_count > 1)
        pop_screen(core);
    if (core->screen_count) {
        /* Park the old root as it is, without leave(). */
        bs_screen *root = &core->screens[--core->screen_count];
        core->parked[root->kind] = *root;
        core->is_parked[root->kind] = true;
    }
    if (core->is_parked[kind]) {
        core->is_parked[kind] = false;
        core->screens[core->screen_count++] = core->parked[kind];
        core->model_dirty = true;
    } else {
        push_screen(core, kind, NULL);
    }
}

static void notify_data_changed(bs_core *core)
{
    for (size_t i = 0; i < core->screen_count; i++)
        if (ops_of(&core->screens[i])->on_data_changed)
            ops_of(&core->screens[i])->on_data_changed(core, &core->screens[i]);
    for (int k = 0; k < BS_SCREEN_KIND_COUNT; k++)
        if (core->is_parked[k] && ops_of(&core->parked[k])->on_data_changed)
            ops_of(&core->parked[k])->on_data_changed(core, &core->parked[k]);
    core->model_dirty = true;
}

/* ---- Watch State and playback --------------------------------------------- */

static int64_t wall_now(const bs_core *core);

void bs_core_mark_watched(bs_core *core, const char *key, bool watched)
{
    char *error = NULL;
    if (!bs_state_mark_watched(core->catalog, key, watched, wall_now(core), &error)) {
        BS_LOG_E("core", "%s", error);
        free(error);
        return;
    }
    BS_LOG_I("core", "marked %s %s", key, watched ? "watched" : "unwatched");
    notify_data_changed(core);
}

void bs_core_mark_episode_watched(bs_core *core, const char *key, bool watched)
{
    bs_ptr_list keys;
    bs_library_episode_file_keys(core->catalog, key, &keys);
    char *series = bs_library_series_key_of(key);
    char *error = NULL;
    int64_t now = wall_now(core);
    bool ok = bs_db_begin(core->catalog, &error);
    for (size_t i = 0; ok && i < keys.count; i++)
        ok = bs_state_mark_watched(core->catalog, keys.items[i], watched, now, &error);
    /* Marking watched is watch activity (wayfinder 04); unwatched isn't. */
    if (ok && watched && series)
        ok = bs_state_touch_series_activity(core->catalog, series, now, &error);
    if (ok)
        ok = bs_db_commit(core->catalog, &error);
    if (!ok) {
        bs_db_rollback(core->catalog);
        BS_LOG_E("core", "%s", error);
    } else {
        BS_LOG_I("core", "marked %s %s (%zu Episode%s)", key, watched ? "watched" : "unwatched", keys.count,
                 keys.count == 1 ? "" : "s");
        notify_data_changed(core);
    }
    free(error);
    free(series);
    bs_ptr_list_clear(&keys, free);
}

void bs_core_play(bs_core *core, const bs_subject *subject, bool from_start)
{
    bs_playback_play(core, core->playback, subject, from_start);
}

void bs_core_data_changed(bs_core *core) { notify_data_changed(core); }
bs_playback *bs_core_playback(const bs_core *core) { return core->playback; }

/* ---- Lifecycle -------------------------------------------------------------- */

static int64_t monotonic_now(const bs_core *core) { return core->ports->clock->monotonic_ms(core->ports->clock->self); }
static int64_t wall_now(const bs_core *core) { return core->ports->clock->wall_ms(core->ports->clock->self); }

bs_core *bs_core_open(const bs_core_init *init, bs_diags *diags)
{
    bs_core *core = bs_xcalloc(1, sizeof *core);
    core->config = init->config;
    core->ports = init->ports;
    core->playback = bs_playback_new();
    bs_model_clear(&core->model);
    if (!open_stores(core, init, diags)) {
        bs_core_close(core);
        return NULL;
    }
    /* Until Home and the rail exist (tickets 07, 15), the Movies grid is
     * the root screen. It shows the local catalog at once; the startup
     * light sync then brings it up to date. */
    core->rail.current = BS_RAIL_MOVIES;
    push_screen(core, BS_SCREEN_movies_grid, NULL);
    core->light_sync_due_ms = monotonic_now(core);
    BS_LOG_D("core", "opened with %d registered screens", (int)BS_SCREEN_KIND_COUNT);
    return core;
}

void bs_core_close(bs_core *core)
{
    if (!core)
        return;
    pop_all_screens(core);
    for (int k = 0; k < BS_SCREEN_KIND_COUNT; k++)
        if (core->is_parked[k] && ops_of(&core->parked[k])->leave)
            ops_of(&core->parked[k])->leave(core, &core->parked[k]);
    bs_playback_free(core, core->playback);
    free(core->screens);
    bs_sync_sonarr_free(core->sonarr_sync);
    bs_model_clear(&core->model);
    sqlite3_close(core->catalog);
    sqlite3_close(core->state);
    free(core);
}

/* ---- Inputs ----------------------------------------------------------------- */

/* The Menu Action, declined by the top screen: opens the Menu overlay for
 * the focused item, or for the content screen's own subject when the focus
 * is on something without one (the Movie page's buttons). Nothing opens
 * over an overlay, or when no entry applies. */
static bool open_menu(bs_core *core)
{
    if (bs_core_overlay_on_top(core))
        return false;
    const bs_screen_model *m = bs_core_model(core);
    const bs_model_item *item = bs_model_focused(m);
    const bs_model_screen *content = bs_model_content(m);
    bs_subject subject = {0};
    const char *title = NULL;
    if (item && item->subject.kind != BS_SUBJECT_NONE) {
        subject = item->subject;
        title = item->lines[0];
    } else if (item && content && content->subject.kind != BS_SUBJECT_NONE) {
        subject = content->subject;
        title = m->info.present ? m->info.title : NULL;
    }
    const bs_menu_entry *entries[1];
    if (!bs_menu_entries_for(core, &subject, entries, 1))
        return false;
    /* The model is rebuilt by the push; copy what it points at. */
    char *key = bs_xstrdup(subject.key);
    /* An Episode's heading names it ("S1·E3 · Title"), whichever item the
     * Menu came from (a row, or the main button reading "Play S1·E4"). */
    char *heading = subject.kind == BS_SUBJECT_EPISODE ? bs_library_episode_heading(core->catalog, key) : NULL;
    if (!heading && title)
        heading = bs_xstrdup(title);
    push_screen(core, BS_SCREEN_menu, &(bs_menu_params){.subject = {subject.kind, key}, .title = heading});
    free(key);
    free(heading);
    return true;
}

void bs_core_on_action(bs_core *core, const bs_action_event *event)
{
    if (bs_rail_on_action_before(core, &core->rail, event)) {
        core->model_dirty = true;
        return;
    }
    bs_screen *screen = top_screen(core);
    if (screen && ops_of(screen)->on_action && ops_of(screen)->on_action(core, screen, event)) {
        core->model_dirty = true;
        return;
    }
    /* Back goes up one level; the screen below kept its own state, so focus
     * is back where it was. Only a section's root has the rail beside it. */
    if (event->action == BS_ACTION_BACK && core->screen_count > 1) {
        pop_screen(core);
        return;
    }
    if (event->action == BS_ACTION_MENU && open_menu(core))
        return;
    if (bs_rail_on_action_declined(core, &core->rail, event)) {
        core->model_dirty = true;
        return;
    }
    BS_LOG_D("core", "action %s not handled", bs_action_name(event->action));
}

void bs_core_on_player_event(bs_core *core, const bs_player_event *event)
{
    if (bs_playback_on_player_event(core, core->playback, event))
        core->model_dirty = true;
}

void bs_core_on_display_result(bs_core *core, bool applied)
{
    BS_LOG_D("core", "display mode %s ignored: no Playback Controller yet", applied ? "applied" : "failed");
}

/* ---- Time ------------------------------------------------------------------- */

static int64_t earliest(int64_t a, int64_t b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

int64_t bs_core_next_deadline_ms(const bs_core *core)
{
    return earliest(core->light_sync_due_ms, bs_playback_next_deadline_ms(core->playback));
}

/* The light sync is asynchronous: the tick starts the /movie request, and
 * its answer (bs_core_on_http_response) is parsed and committed here on the
 * core's thread, then the art is asked for. */
static void start_light_sync(bs_core *core)
{
    const bs_http_port *http = core->ports->http;
    if (!http || !http->start) {
        BS_LOG_W("sync", "Radarr sync failed; keeping the last good catalog: there is no network access");
        return;
    }
    char *url = bs_sync_radarr_light_url(&core->config->radarr);
    core->light_sync_request = ++core->next_request_id;
    /* The answer may come back inside start (see ports.h). */
    http->start(http->self,
                &(bs_http_request){.url = url, .api_key = core->config->radarr.api_key,
                                   .timeout_ms = BS_HTTP_CATALOG_TIMEOUT_MS},
                core->light_sync_request);
    free(url);
}

static void finish_light_sync(bs_core *core, bs_http_response *response)
{
    int64_t started = monotonic_now(core);
    bs_ptr_list before;
    bs_artwork_catalog_handles(core->catalog, &before);
    bs_sync_result result;
    bs_sync_radarr_light_apply(core->catalog, &core->config->radarr, response, wall_now(core), &result);
    if (result.ok) {
        BS_LOG_I("sync", "Radarr: %zu Movies, %zu changed; parsed and committed in %lld ms", result.title_count,
                 result.changed.count, (long long)(monotonic_now(core) - started));
        bs_ptr_list after;
        bs_artwork_catalog_handles(core->catalog, &after);
        bs_artwork_forget_gone(&before, &after, core->ports->artwork);
        bs_ptr_list_clear(&after, free);
        bs_artwork_request_library(core->catalog, &core->config->radarr, core->ports->artwork);
        if (result.changed.count)
            notify_data_changed(core);
    }
    bs_ptr_list_clear(&before, free);
    bs_sync_result_clear(&result);
}

/* ---- The Sonarr light sync ---------------------------------------------------- */

/* Starts /series; its answer starts the Episode requests, and the last
 * Episode answer commits the lot (catalog_sync.h has the steps). */
static void start_sonarr_sync(bs_core *core)
{
    const bs_http_port *http = core->ports->http;
    if (!http || !http->start) {
        BS_LOG_W("sync", "Sonarr sync failed; keeping the last good catalog: there is no network access");
        return;
    }
    char *url = bs_sync_sonarr_series_url(&core->config->sonarr);
    core->sonarr_series_request = ++core->next_request_id;
    core->sonarr_parse_ms = 0;
    http->start(http->self,
                &(bs_http_request){.url = url, .api_key = core->config->sonarr.api_key,
                                   .timeout_ms = BS_HTTP_CATALOG_TIMEOUT_MS},
                core->sonarr_series_request);
    free(url);
}

static void finish_sonarr_sync(bs_core *core)
{
    bs_sonarr_sync *sync = core->sonarr_sync;
    core->sonarr_sync = NULL;
    core->sonarr_episodes_count = 0;
    int64_t started = monotonic_now(core);
    bs_ptr_list before;
    bs_artwork_catalog_handles(core->catalog, &before);
    bs_sync_result result;
    bs_sync_sonarr_commit(sync, core->catalog, wall_now(core), &result);
    if (result.ok) {
        BS_LOG_I("sync",
                 "Sonarr: %zu Series, Episodes fetched for %zu (%zu failed), %zu Episodes; %zu changed;"
                 " parsed in %lld ms, committed in %lld ms",
                 result.title_count, result.episodes_fetched, result.episodes_failed, result.episode_count,
                 result.changed.count, (long long)core->sonarr_parse_ms, (long long)(monotonic_now(core) - started));
        bs_ptr_list after;
        bs_artwork_catalog_handles(core->catalog, &after);
        bs_artwork_forget_gone(&before, &after, core->ports->artwork);
        bs_ptr_list_clear(&after, free);
        bs_artwork_request_series(core->catalog, &core->config->sonarr, core->ports->artwork);
        if (result.changed.count)
            notify_data_changed(core);
    }
    bs_ptr_list_clear(&before, free);
    bs_sync_result_clear(&result);
    bs_sync_sonarr_free(sync);
}

static void on_sonarr_series(bs_core *core, bs_http_response *response)
{
    int64_t started = monotonic_now(core);
    bs_sonarr_sync *sync = bs_sync_sonarr_series_apply(core->catalog, &core->config->sonarr, response);
    core->sonarr_parse_ms += monotonic_now(core) - started;
    if (!sync)
        return;
    size_t wanted = bs_sync_sonarr_wanted(sync);
    /* Set everything up before the first start: answers may come back
     * inside it, and the last one finishes (and frees) the sync. */
    bs_ptr_list urls = {0};
    for (size_t i = 0; i < wanted; i++)
        bs_ptr_list_push(&urls, bs_sync_sonarr_episodes_url(sync, i));
    core->sonarr_sync = sync;
    core->sonarr_episodes_base = core->next_request_id + 1;
    core->sonarr_episodes_count = wanted;
    core->sonarr_episodes_answered = 0;
    core->next_request_id += wanted;
    uint64_t base = core->sonarr_episodes_base;
    if (!wanted)
        finish_sonarr_sync(core);
    const bs_http_port *http = core->ports->http;
    for (size_t i = 0; i < wanted; i++)
        http->start(http->self,
                    &(bs_http_request){.url = urls.items[i], .api_key = core->config->sonarr.api_key,
                                       .timeout_ms = BS_HTTP_CATALOG_TIMEOUT_MS},
                    base + i);
    bs_ptr_list_clear(&urls, free);
}

/* Whether `id` is one of the current Sonarr sync's Episode requests. */
static bool is_sonarr_episodes(const bs_core *core, uint64_t id)
{
    return core->sonarr_sync && id >= core->sonarr_episodes_base &&
           id < core->sonarr_episodes_base + core->sonarr_episodes_count;
}

static void on_sonarr_episodes(bs_core *core, uint64_t id, bs_http_response *response)
{
    int64_t started = monotonic_now(core);
    bs_sync_sonarr_episodes_apply(core->sonarr_sync, (size_t)(id - core->sonarr_episodes_base), response);
    core->sonarr_parse_ms += monotonic_now(core) - started;
    if (++core->sonarr_episodes_answered == core->sonarr_episodes_count)
        finish_sonarr_sync(core);
}

void bs_core_on_http_response(bs_core *core, uint64_t id, bs_http_response *response)
{
    if (id && id == core->light_sync_request) {
        core->light_sync_request = 0;
        finish_light_sync(core, response);
        return;
    }
    if (id && id == core->sonarr_series_request) {
        core->sonarr_series_request = 0;
        on_sonarr_series(core, response);
        return;
    }
    if (id && is_sonarr_episodes(core, id)) {
        on_sonarr_episodes(core, id, response);
        return;
    }
    BS_LOG_D("core", "HTTP answer %llu ignored: nothing is waiting for it", (unsigned long long)id);
}

void bs_core_tick(bs_core *core)
{
    int64_t now = monotonic_now(core);
    if (core->light_sync_due_ms >= 0 && now >= core->light_sync_due_ms) {
        /* No retry is scheduled on failure: the quick check (ticket 17) is
         * the retry. */
        core->light_sync_due_ms = -1;
        core->model_dirty = true;
        if (!core->light_sync_request)
            start_light_sync(core);
        if (!core->sonarr_series_request && !core->sonarr_sync)
            start_sonarr_sync(core);
    }
    if (bs_playback_tick(core, core->playback, now))
        core->model_dirty = true;
}

/* ---- Screen Model ------------------------------------------------------------ */

const bs_screen_model *bs_core_model(bs_core *core)
{
    if (!core->model_dirty)
        return &core->model;
    bs_model_clear(&core->model);
    for (size_t i = 0; i < core->screen_count; i++) {
        const bs_screen *screen = &core->screens[i];
        if (ops_of(screen)->build_stack_entry)
            ops_of(screen)->build_stack_entry(core, screen, &core->model);
        else
            bs_model_push_screen(&core->model, screen->kind, BS_SUBJECT_NONE, NULL);
    }
    /* The content is the topmost screen that isn't an overlay. */
    size_t content = core->screen_count;
    while (content > 0 && ops_of(&core->screens[content - 1])->overlay)
        content--;
    if (content > 0) {
        const bs_screen *screen = &core->screens[content - 1];
        core->model.content_screen = (int)content - 1;
        if (ops_of(screen)->build_model)
            ops_of(screen)->build_model(core, screen, &core->model);
    }
    const bs_screen *top = top_screen(core);
    if (top && ops_of(top)->overlay) {
        bs_screen_model scratch = {0};
        bs_model_clear(&scratch);
        if (ops_of(top)->build_model)
            ops_of(top)->build_model(core, top, &scratch);
        bs_model_take_overlay(&core->model, &scratch, top->kind);
        bs_model_clear(&scratch);
        core->model.focus = (bs_focus){-1, -1}; /* the overlay has it */
    }
    bs_rail_build_model(core, &core->rail, &core->model);
    core->model.quit_requested = core->quit_requested;
    core->model.next_deadline_ms = bs_core_next_deadline_ms(core);
    core->model.revision = ++core->model_revision;
    core->model_dirty = false;
    return &core->model;
}

/* ---- For screens ---------------------------------------------------------------- */

sqlite3 *bs_core_library_db(const bs_core *core) { return core->catalog; }
const bs_config *bs_core_config(const bs_core *core) { return core->config; }
const bs_ports *bs_core_ports(const bs_core *core) { return core->ports; }
int64_t bs_core_wall_ms(const bs_core *core) { return wall_now(core); }

const bs_screen *bs_core_content_screen(const bs_core *core)
{
    for (size_t i = core->screen_count; i-- > 0;)
        if (!ops_of(&core->screens[i])->overlay)
            return &core->screens[i];
    return NULL;
}
