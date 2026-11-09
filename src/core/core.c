#include "core/core.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "core/artwork.h"
#include "core/background_checks.h"
#include "core/catalog_sync.h"
#include "core/core_internal.h"
#include "core/input_mapper.h"
#include "core/library.h"
#include "core/log.h"
#include "core/menu.h"
#include "core/playback.h"
#include "core/rail.h"
#include "core/screens/error_page.h"
#include "core/screens/screen.h"
#include "core/store/catalog.h"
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

    bs_input_mapper *mapper; /* keys and held buttons -> Actions (input_mapper.c) */
    bs_rail rail;
    bool rail_auto; /* the rail holds focus only because the root had nothing to focus */
    bool quit_requested;
    /* Section roots set aside by bs_core_switch_section, so a section keeps
     * its state (grid position, Search query) while bigscreen runs. */
    bs_screen parked[BS_SCREEN_KIND_COUNT];
    bool is_parked[BS_SCREEN_KIND_COUNT];

    bs_screen_model model;
    bool model_dirty;

    int64_t light_sync_due_ms; /* monotonic; -1 = not scheduled */
    /* (request ids come from the file-level counter below, unique across
     * cores, so a late answer meant for a core closed by Try again can't
     * match a request of the new one) */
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
    /* Ticket 20 */
    bs_notices *notices;
    bs_bg_checks *checks;
    bool checks_due;        /* start the background checks on the next tick */
    bool retry_requested;   /* the Error page's Try again */
};

/* Revisions are numbered across cores, so the renderer, which compares them,
 * can't mistake a replacement core (after Try again) for the one before. */
static uint64_t model_revision;
/* HTTP start and fs probe_start ids. */
static uint64_t next_request_id;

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

bool bs_core_root_has_focus_target(const bs_core *core)
{
    if (core->screen_count != 1)
        return true;
    const bs_screen *root = &core->screens[0];
    return !ops_of(root)->has_focus_target || ops_of(root)->has_focus_target(core, root);
}

/* A section root with nothing to focus (empty Home): the rail holds it.
 * When the rail took focus that way and nobody has touched it since, focus
 * goes back to the content as soon as it has something (Home filling in
 * after the first sync). */
static void rail_if_nothing_to_focus(bs_core *core)
{
    bool target = bs_core_root_has_focus_target(core);
    if (core->rail_auto && core->rail.focused && target) {
        core->rail.focused = false;
        core->rail_auto = false;
        core->model_dirty = true;
        return;
    }
    if (core->rail.focused || target)
        return;
    core->rail.focused = true;
    core->rail_auto = true;
    core->rail.cursor = core->rail.current;
    core->model_dirty = true;
}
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
    rail_if_nothing_to_focus(core);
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
    rail_if_nothing_to_focus(core);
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

/* The Input Mapper over [keys]; skipped entries become Notices. */
static bs_input_mapper *make_mapper(bs_core *core, const bs_core_init *init)
{
    bs_check_report problems = {0};
    bs_input_mapper *m = bs_input_mapper_new(init->config, init->key_name_known, &problems);
    for (size_t i = 0; i < problems.count; i++)
        bs_core_notice_raise(core, problems.items[i].key[0] ? problems.items[i].key : "keys", "%s",
                             problems.items[i].message);
    bs_check_report_clear(&problems);
    return m;
}

bs_core *bs_core_open(const bs_core_init *init, bs_diags *diags)
{
    bs_core *core = bs_xcalloc(1, sizeof *core);
    core->config = init->config;
    core->ports = init->ports;
    core->playback = bs_playback_new();
    core->notices = bs_notices_new();
    core->checks = bs_bg_checks_new();
    core->light_sync_due_ms = -1;
    bs_model_clear(&core->model);
    core->mapper = make_mapper(core, init);
    if (!init->config) {
        /* Error mode: nothing to browse, so no stores and no sync; the
         * Error page lists what's wrong. */
        bs_error_page_params params = {.report = init->startup_report};
        push_screen(core, BS_SCREEN_error_page, &params);
        BS_LOG_I("core", "opened in error mode");
        return core;
    }
    if (!open_stores(core, init, diags)) {
        bs_core_close(core);
        return NULL;
    }
    core->checks_due = init->run_background_checks;
    /* Home is the start screen. It shows the local catalog at once; the
     * startup light sync then brings it up to date. */
    core->rail.current = BS_RAIL_HOME;
    push_screen(core, BS_SCREEN_home, NULL);
    rail_if_nothing_to_focus(core);
    core->light_sync_due_ms = monotonic_now(core);
    BS_LOG_D("core", "opened with %d registered screens", (int)BS_SCREEN_KIND_COUNT);
    return core;
}

bs_core *bs_core_open_for_startup(const bs_startup *startup, const bs_ports *ports, const bs_dirs *dirs,
                                  bool run_background_checks)
{
    bs_diags diags = {0};
    bs_core *core = NULL;
    if (bs_startup_ok(startup) && startup->config_result && startup->config_result->config) {
        core = bs_core_open(&(bs_core_init){.config = startup->config_result->config,
                                           .ports = ports,
                                           .dirs = dirs,
                                           .run_background_checks = run_background_checks},
                            &diags);
        for (size_t i = 0; i < diags.count; i++)
            BS_LOG_E("startup", "%s", diags.items[i].message);
    }
    if (core) {
        bs_diags_clear(&diags);
        return core;
    }
    /* Nothing to browse: the Error page lists the blocking failures, or what
     * stopped the stores opening. */
    bs_check_report extra = {0};
    for (size_t i = 0; i < diags.count; i++)
        bs_check_report_add(&extra, BS_CHECK_FAIL, "", "%s", diags.items[i].message);
    core = bs_core_open(&(bs_core_init){.ports = ports,
                                       .dirs = dirs,
                                       .startup_report = diags.count ? &extra : &startup->report},
                        &diags);
    bs_check_report_clear(&extra);
    bs_diags_clear(&diags);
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
    bs_input_mapper_free(core->mapper);
    bs_notices_free(core->notices);
    bs_bg_checks_free(core->checks);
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
    if (event->phase == BS_ACTION_RELEASE) {
        /* Only a screen that asks for releases sees them (action.h). */
        bs_screen *top = top_screen(core);
        if (top && ops_of(top)->wants_releases && ops_of(top)->on_action(core, top, event))
            core->model_dirty = true;
        return;
    }
    core->rail_auto = false; /* the Household is driving now */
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
    /* "/" from anywhere: no screen wanted it (playback and overlays do), so
     * open the Search section. */
    if (event->action == BS_ACTION_SEARCH && !bs_core_overlay_on_top(core)) {
        bs_rail_select(core, &core->rail, BS_RAIL_SEARCH);
        core->model_dirty = true;
        return;
    }
    BS_LOG_D("core", "action %s not handled", bs_action_name(event->action));
}

/* ---- Raw input -------------------------------------------------------------- */

static void emit_to_core(void *user, const bs_action_event *event) { bs_core_on_action(user, event); }

static bs_input_context input_context(bs_core *core)
{
    const bs_screen_model *m = bs_core_model(core);
    bs_input_context ctx = {.text_mode = m->wants_text,
                            .error_page = core->screen_count && bs_core_top_kind(core) == BS_SCREEN_error_page};
    /* "16/s after 2 s in grids and Episode lists": the focused section's
     * kind decides, so Search's results grid counts and a page's buttons,
     * tabs or the on-screen keyboard don't. */
    if (!m->overlay.active && m->focus.section >= 0 && (size_t)m->focus.section < m->section_count) {
        bs_section_kind kind = m->sections[m->focus.section].kind;
        ctx.fast_repeat = kind == BS_SECTION_GRID || kind == BS_SECTION_EPISODE_LIST;
    }
    return ctx;
}

void bs_core_on_key(bs_core *core, const bs_raw_key *key)
{
    bs_input_context ctx = input_context(core);
    bs_input_mapper_on_key(core->mapper, key, monotonic_now(core), &ctx, emit_to_core, core);
}

void bs_core_on_held_action(bs_core *core, const char *source, bs_action action, bool down)
{
    bs_input_mapper_on_held(core->mapper, source, action, down, monotonic_now(core), emit_to_core, core);
}

void bs_core_on_text(bs_core *core, const char *utf8)
{
    const bs_screen *content = bs_core_content_screen(core);
    if (!content || bs_core_overlay_on_top(core) || !ops_of(content)->on_text)
        return;
    if (ops_of(content)->on_text(core, (bs_screen *)content, utf8))
        core->model_dirty = true;
}

void bs_core_on_player_event(bs_core *core, const bs_player_event *event)
{
    if (bs_playback_on_player_event(core, core->playback, event))
        core->model_dirty = true;
}

void bs_core_on_display_result(bs_core *core, bool applied)
{
    if (bs_playback_on_display_result(core, core->playback, applied))
        core->model_dirty = true;
}

/* ---- Time ------------------------------------------------------------------- */

static int64_t earliest(int64_t a, int64_t b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

int64_t bs_core_next_deadline_ms(const bs_core *core)
{
    int64_t next = earliest(core->light_sync_due_ms, bs_playback_next_deadline_ms(core->playback));
    next = earliest(next, bs_notices_next_deadline_ms(core->notices));
    next = earliest(next, bs_input_mapper_next_deadline_ms(core->mapper));
    return core->checks_due ? monotonic_now(core) : next;
}

/* ---- Notices ------------------------------------------------------------------- */

/* The toast is held while a playback session is on and shown after it. */
static bool notices_sync(bs_core *core)
{
    bool changed = bs_notices_sync(core->notices, monotonic_now(core), bs_playback_active(core->playback));
    if (changed)
        core->model_dirty = true;
    return changed;
}

void bs_core_notice_raise(bs_core *core, const char *key, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *sentence = bs_xvasprintf(fmt, ap);
    va_end(ap);
    if (bs_notices_raise(core->notices, key, sentence)) {
        BS_LOG_I("notice", "raised %s: %s", key, sentence);
        core->model_dirty = true;
    }
    free(sentence);
    notices_sync(core);
}

void bs_core_notice_clear(bs_core *core, const char *key)
{
    if (bs_notices_clear(core->notices, key)) {
        BS_LOG_I("notice", "cleared %s", key);
        core->model_dirty = true;
    }
    notices_sync(core);
}

void bs_core_notice_dismiss(bs_core *core, const char *key)
{
    if (bs_notices_dismiss(core->notices, key)) {
        core->model_dirty = true;
        notify_data_changed(core); /* the Notices page reloads */
    }
    notices_sync(core);
}

const char *bs_core_notice_sentence(const bs_core *core, const char *key)
{
    return bs_notices_sentence(core->notices, key);
}

const bs_notices *bs_core_notices(const bs_core *core) { return core->notices; }

void bs_core_request_retry(bs_core *core)
{
    core->retry_requested = true;
    core->model_dirty = true;
}

uint64_t bs_core_next_request_id(bs_core *core) { return ++next_request_id; }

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
    core->light_sync_request = ++next_request_id;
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
        /* The age "Showing your library as of ..." counts from here. This
         * is the one write to catalog.db outside a sync's transaction. */
        bs_catalog_record_sync(core->catalog, "radarr", wall_now(core));
        bs_core_source_recovered(core, BS_RADARR);
        bs_bg_checks_on_radarr_synced(core, core->checks);
    } else {
        bs_core_source_problem(core, BS_RADARR, result.error ? result.error : "Its Movies couldn't be fetched.");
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
    core->sonarr_series_request = ++next_request_id;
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
        /* As for Radarr: the age counts from here, and a good sync clears
         * the unreachable Notice. */
        bs_catalog_record_sync(core->catalog, "sonarr", wall_now(core));
        bs_core_source_recovered(core, BS_SONARR);
    } else {
        bs_core_source_problem(core, BS_SONARR, result.error ? result.error : "Its Series couldn't be saved.");
    }
    bs_ptr_list_clear(&before, free);
    bs_sync_result_clear(&result);
    bs_sync_sonarr_free(sync);
}

static void on_sonarr_series(bs_core *core, bs_http_response *response)
{
    int64_t started = monotonic_now(core);
    char *error = NULL;
    bs_sonarr_sync *sync = bs_sync_sonarr_series_apply(core->catalog, &core->config->sonarr, response, &error);
    core->sonarr_parse_ms += monotonic_now(core) - started;
    if (!sync) {
        bs_core_source_problem(core, BS_SONARR, error ? error : "Its Series couldn't be fetched.");
        free(error);
        return;
    }
    size_t wanted = bs_sync_sonarr_wanted(sync);
    /* Set everything up before the first start: answers may come back
     * inside it, and the last one finishes (and frees) the sync. */
    bs_ptr_list urls = {0};
    for (size_t i = 0; i < wanted; i++)
        bs_ptr_list_push(&urls, bs_sync_sonarr_episodes_url(sync, i));
    core->sonarr_sync = sync;
    core->sonarr_episodes_base = next_request_id + 1;
    core->sonarr_episodes_count = wanted;
    core->sonarr_episodes_answered = 0;
    next_request_id += wanted;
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
    if (bs_bg_checks_on_http(core, core->checks, id, response))
        return;
    BS_LOG_D("core", "HTTP answer %llu ignored: nothing is waiting for it", (unsigned long long)id);
}

void bs_core_on_fs_result(bs_core *core, uint64_t id, int err)
{
    if (bs_bg_checks_on_fs(core, core->checks, id, err))
        return;
    BS_LOG_D("core", "file probe answer %llu ignored: nothing is waiting for it", (unsigned long long)id);
}

void bs_core_tick(bs_core *core)
{
    int64_t now = monotonic_now(core);
    if (core->checks_due) {
        /* After the first screen is up: the checks run in the background. */
        core->checks_due = false;
        bs_bg_checks_start(core, core->checks);
    }
    notices_sync(core);
    if (bs_input_mapper_next_deadline_ms(core->mapper) >= 0) {
        bs_input_context ctx = input_context(core);
        bs_input_mapper_tick(core->mapper, now, &ctx, emit_to_core, core);
    }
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
    notices_sync(core);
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
    core->model.retry_requested = core->retry_requested;
    for (size_t i = 0; i < bs_notices_count(core->notices); i++)
        bs_model_add_notice(&core->model, bs_notices_key_at(core->notices, i), bs_notices_sentence_at(core->notices, i));
    bs_model_set_toast(&core->model, bs_notices_toast(core->notices));
    {
        const bs_screen *content_screen = bs_core_content_screen(core);
        core->model.wants_text = content_screen && ops_of(content_screen)->on_text && !bs_core_overlay_on_top(core);
    }
    core->model.next_deadline_ms = bs_core_next_deadline_ms(core);
    core->model.revision = ++model_revision;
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
