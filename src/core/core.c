#include "core/core.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/background_checks.h"
#include "core/edge_scroll.h"
#include "core/core_internal.h"
#include "core/fs_errors.h"
#include "core/help.h"
#include "core/input_mapper.h"
#include "core/library.h"
#include "core/log.h"
#include "core/menu.h"
#include "core/pad_mapper.h"
#include "core/playback.h"
#include "core/rail.h"
#include "core/screens/error_page.h"
#include "core/screens/library_wait.h"
#include "core/screens/screen.h"
#include "core/store/catalog.h"
#include "core/store/db.h"
#include "core/store/state.h"
#include "core/sync_runner.h"
#include "core/tunables.h"
#include "core/util.h"

/* The deepest real stack is four (root, page, playback, overlay); a push
 * past this is refused (X-6). */
#define BS_SCREEN_STACK_MAX 8

struct bs_core {
    uint64_t id; /* bs_core_id: never repeats in a process */
    const bs_config *config;
    const bs_ports *ports;
    sqlite3 *catalog; /* catalog.db, with state.db attached as "state" */
    uint64_t household_writes; /* rows of the Household's state written (bs_core_household_writes) */

    bs_screen screens[BS_SCREEN_STACK_MAX]; /* the stack, bottom first */
    size_t screen_count;
    uint64_t reloads; /* on_data_changed calls made (bs_core_reload_count) */

    bs_input_mapper *mapper; /* keys and held buttons -> Actions (input_mapper.c) */
    bs_pad_mapper *pad;      /* gamepad events -> intents (pad_mapper.c, device_input.c) */
    bs_rail rail;
    bool rail_auto; /* the rail holds focus only because the root had nothing to focus */
    bool quit_requested;
    /* The reload being made is of a screen that went stale while hidden
     * (shown_again; bs_core_change_while_hidden, CS-1). */
    bool change_while_hidden;
    /* Section roots set aside by bs_core_switch_section, so a section keeps
     * its state (grid position, Search query) while bigscreen runs. */
    bs_screen parked[BS_SCREEN_KIND_COUNT];
    bool is_parked[BS_SCREEN_KIND_COUNT];

    bs_screen_model model;
    bool model_dirty;

    /* Catalog Sync (sync_runner.h); NULL in error mode. Its request ids
     * come from the file-level counter below, unique across cores, so a
     * late answer meant for a core closed by Try again can't match a
     * request of the new one. */
    bs_sync_runner *sync;
    /* First launch (nothing ever synced): "Getting your library…" is the
     * root until Movies and the Series list are in. */
    bool first_launch;
    /* For --sync-once (bs_core_sync_ok, Codex PX-7), by bs_source_kind: a
     * sync of the source was stored since the core opened, and the last
     * failed check's sentence (cleared by the next stored sync). */
    bool synced[2];
    char *sync_error[2];
    char *sync_outcome; /* bs_core_sync_ok's *why */
    int64_t first_retry_due_ms; /* monotonic; the failed variant's 30 s retry; -1 = none */

    bs_playback *playback; /* the Playback Controller (playback.c) */
    /* The Search Index (bs_core_search_index): built in slices at idle. */
    bs_search_index *search_index;     /* what Search uses; NULL until the first build ends */
    bs_search_builder *search_builder; /* a build under way; NULL = none */
    bool search_stale;                 /* Titles changed since the index (or the build) began */
    int64_t search_retry_ms;           /* after a failed build, none starts before this (monotonic) */
    uint64_t search_generation;        /* indexes swapped in so far */
    /* Ticket 20 */
    bs_notices *notices;
    bs_bg_checks *checks;
    bool checks_due;        /* start the background checks on the next tick */
    bool retry_requested;   /* the Error page's Try again */
    /* Windows ticket 34 */
    uint32_t fullscreen_toggles; /* toggle_fullscreen presses taken */
    /* Windows ticket 36: the keys overlay. While it is open the core takes
     * every input; `swallowed` holds the Actions whose press it took, so
     * their releases don't reach the screen beneath either. */
    bool help_open;
    int64_t help_due_ms; /* monotonic: it closes by itself; only while open */
    bool help_swallowed[BS_ACTION_COUNT];
    /* Windows ticket 46 */
    bs_wheel_gesture wheel;
    /* Windows ticket 47: the mouse's edge scroll on a card row. */
    bs_edge_scroll edge;
    /* Windows ticket 56: what took the last press, for the first key's log. */
    const char *taken_by;
    /* Ticket 66: the first key's line, while its press is being handled
     * (bs_core_first_key_now). */
    struct {
        bool pending;
        const bs_raw_key *key;
        char state[160];
    } first_key;
};

/* Revisions are numbered across cores, so the renderer, which compares them,
 * can't mistake a replacement core (after Try again) for the one before. */
static uint64_t model_revision;
/* HTTP start and fs probe_start ids. */
static uint64_t next_request_id;

/* ---- Stores --------------------------------------------------------------- */

static sqlite3 *open_store(const bs_core_init *init, const char *dir, const char *label, const char *path,
                           const bs_migration *migrations, size_t count, bool rebuildable, bs_diags *diags)
{
    const bs_fs_port *fs = init->ports->fs;
    int err = fs->make_dirs(fs->self, dir, 0700);
    if (err) {
        char *shown = bs_path_display(fs->path_style, dir);
        bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't create its %s folder %s (%s). Check that folder's permissions.",
                     label, shown, bs_fs_strerror(err));
        free(shown);
        return NULL;
    }
    char *error = NULL;
    sqlite3 *db = bs_db_open(path, fs->path_style, migrations, count, rebuildable, &error);
    if (!db) {
        char *shown = bs_path_display(fs->path_style, path);
        bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't open %s: %s.", shown, error);
        free(shown);
        free(error);
    }
    return db;
}

/* SQLite's update hook on the catalog connection: a row of state.db
 * (attached as "state") written, other than a Catalog Sync's sightings
 * (movie_arrival, episode_arrival) and its commit marks in store_info
 * (sync_mark_<source>, D-sync step 6), which a sync writes on its own
 * schedule. What is left is the Household's: Watch State and Resume
 * Points, follows, grid sort and filter, track choices. */
static void state_row_written(void *user, int op, const char *db, const char *table, sqlite3_int64 rowid)
{
    (void)op;
    (void)rowid;
    bs_core *core = user;
    if (db && strcmp(db, "state") == 0 && table && strcmp(table, "movie_arrival") != 0 &&
        strcmp(table, "episode_arrival") != 0 && strcmp(table, "store_info") != 0)
        core->household_writes++;
}

static bool open_stores(bs_core *core, const bs_core_init *init, bs_diags *diags)
{
    char *catalog_path = bs_dirs_catalog_db(init->dirs);
    char *state_path = bs_dirs_state_db(init->dirs);
    /* state.db's own connection only brings it up to date; from then on it
     * is read and written through the catalog connection's attach. */
    sqlite3 *state = open_store(init, init->dirs->data, "data", state_path, bs_state_migrations,
                                bs_state_migration_count, false, diags);
    bool state_ok = state != NULL;
    sqlite3_close(state);
    core->catalog = open_store(init, init->dirs->cache, "cache", catalog_path, bs_catalog_migrations,
                               bs_catalog_migration_count, true, diags);
    bool ok = core->catalog && state_ok;
    if (ok) {
        char *error = NULL;
        ok = bs_db_attach(core->catalog, state_path, "state", &error);
        if (!ok) {
            char *shown = bs_path_display(init->ports->fs->path_style, state_path);
            bs_diags_add(diags, BS_ERROR, "", 0, "bigscreen can't open %s: %s.", shown, error);
            free(shown);
            free(error);
        }
    }
    if (ok) { /* a mark made under other [[path_map]] rules is forgotten (ticket 21) */
        char *error = NULL;
        if (!bs_catalog_revalidate_unplayable(core->catalog, init->config->path_map, init->config->path_map_count,
                                              &error)) {
            BS_LOG_E("library", "%s", error);
            free(error);
        }
    }
    if (ok) /* every write to state.db goes through this connection */
        sqlite3_update_hook(core->catalog, state_row_written, core);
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
static void pop_screen(bs_core *core, bool show);

void bs_core_push_screen(bs_core *core, bs_screen_kind kind, const void *params) { push_screen(core, kind, params); }
void bs_core_pop_screen(bs_core *core) { pop_screen(core, true); }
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
void bs_core_rail_if_nothing_to_focus(bs_core *core)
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

bool bs_core_rail_present(const bs_core *core)
{
    const bs_screen *content = bs_core_content_screen(core);
    return content && !ops_of(content)->no_rail;
}

void bs_core_request_quit(bs_core *core)
{
    core->quit_requested = true;
    core->model_dirty = true;
}

static void push_screen(bs_core *core, bs_screen_kind kind, const void *params)
{
    if (core->screen_count == BS_SCREEN_STACK_MAX) {
        BS_LOG_E("core", "screen stack full (%d): %s not opened", BS_SCREEN_STACK_MAX, bs_screen_table[kind]->name);
        return;
    }
    bs_screen *screen = &core->screens[core->screen_count++];
    *screen = (bs_screen){.kind = kind};
    if (ops_of(screen)->enter)
        ops_of(screen)->enter(core, screen, params);
    core->model_dirty = true;
}

static void reload(bs_core *core, bs_screen *screen)
{
    screen->stale = 0;
    core->reloads++;
    ops_of(screen)->on_data_changed(core, screen);
}

/* The content screen is on screen again (ticket 17's on_shown): a change
 * that came while it was hidden is applied first (ADR 0013). */
static void shown_again(bs_core *core, bs_screen *screen)
{
    if (!screen)
        return;
    if (screen->stale && ops_of(screen)->on_data_changed) {
        core->change_while_hidden = true;
        reload(core, screen);
        core->change_while_hidden = false;
    }
    if (ops_of(screen)->on_shown)
        ops_of(screen)->on_shown(core, screen);
}

/* `show` false: the screen beneath is about to be popped or parked too
 * (a section switch), so it isn't shown again. */
static void pop_screen(bs_core *core, bool show)
{
    if (!core->screen_count)
        return;
    bs_screen *screen = &core->screens[--core->screen_count];
    bool overlay = ops_of(screen)->overlay;
    if (ops_of(screen)->leave)
        ops_of(screen)->leave(core, screen);
    core->model_dirty = true;
    /* An overlay closing doesn't count: the screen under it stayed shown. */
    if (show && !overlay && core->screen_count && !bs_core_overlay_on_top(core)) {
        shown_again(core, top_screen(core));
        if (core->screen_count == 1) /* a stale root may have emptied or filled */
            bs_core_rail_if_nothing_to_focus(core);
    }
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
        pop_screen(core, false);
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
        shown_again(core, top_screen(core));
    } else {
        push_screen(core, kind, NULL);
    }
    bs_core_rail_if_nothing_to_focus(core);
}

/* `changes`: bs_change bits. A screen reloads only for those it lists, and
 * only when it is on screen; a hidden one goes stale (ADR 0013). */
static void notify_data_changed(bs_core *core, unsigned changes)
{
    if (changes & BS_CHANGE_TITLES)
        bs_playback_on_titles_changed(core, core->playback); /* Codex KD-02 */
    /* The content screen is the topmost one that isn't an overlay (as in
     * bs_core_model). It and an overlay above it are on screen: exact now. */
    size_t content = core->screen_count;
    while (content > 0 && ops_of(&core->screens[content - 1])->overlay)
        content--;
    for (size_t i = 0; i < core->screen_count; i++) {
        bs_screen *s = &core->screens[i];
        unsigned wanted = changes & ops_of(s)->reloads_on;
        if (!wanted || !ops_of(s)->on_data_changed)
            continue;
        if (content > 0 && i >= content - 1) {
            /* Codex KS04: a pending edge scroll keeps a section index, which
             * the reload may give to another row. Stop it; the next mouse
             * move starts it again on the row under the pointer. */
            if (i == content - 1)
                bs_edge_scroll_stop(&core->edge, false);
            reload(core, s);
        } else
            s->stale |= wanted;
    }
    for (int k = 0; k < BS_SCREEN_KIND_COUNT; k++)
        if (core->is_parked[k])
            core->parked[k].stale |= changes & ops_of(&core->parked[k])->reloads_on;
    if (changes & BS_CHANGE_TITLES)
        core->search_stale = true; /* rebuilt at idle; Search keeps the old one until then */
    core->model_dirty = true;
    bs_core_rail_if_nothing_to_focus(core);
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
    notify_data_changed(core, BS_CHANGE_WATCH);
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
        notify_data_changed(core, BS_CHANGE_WATCH);
    }
    free(error);
    free(series);
    bs_ptr_list_clear(&keys, free);
}

void bs_core_mark_episodes(bs_core *core, const char *series_key, int season, bool watched)
{
    sqlite3 *db = core->catalog;
    int64_t now = wall_now(core);
    bs_library_episodes eps = {0};
    char *error = NULL;
    bool ok = series_key && bs_library_series_episodes(db, series_key, now, &eps) && bs_db_begin(db, &error);
    size_t marked = 0;
    for (size_t i = 0; ok && i < eps.count; i++) {
        const bs_library_episode *e = &eps.items[i];
        if (!e->file_id || (season >= 0 && e->season != season))
            continue;
        ok = bs_state_mark_watched(db, e->key, watched, now, &error);
        marked++;
    }
    if (ok && watched)
        ok = bs_state_touch_series_activity(db, series_key, now, &error);
    else if (ok && season < 0)
        ok = bs_state_clear_series_activity(db, series_key, &error);
    if (ok)
        ok = bs_db_commit(db, &error);
    if (!ok) {
        bs_db_rollback(db);
        BS_LOG_E("core", "%s", error ? error : "bulk mark failed");
    } else {
        BS_LOG_I("core", "marked %zu Episode%s of %s %s", marked, marked == 1 ? "" : "s", series_key,
                 watched ? "watched" : "unwatched");
        notify_data_changed(core, BS_CHANGE_WATCH);
    }
    free(error);
    bs_library_episodes_clear(&eps);
}

void bs_core_set_follow(bs_core *core, const char *series_key, bs_follow_state follow)
{
    char *error = NULL;
    if (series_key && bs_state_set_follow(core->catalog, series_key, follow, &error)) {
        BS_LOG_I("core", "%s is now %s", series_key,
                 follow == BS_FOLLOW_FOLLOWING ? "Following" : follow == BS_FOLLOW_IGNORED ? "Ignored" : "Automatic");
        notify_data_changed(core, BS_CHANGE_WATCH);
    } else if (error) {
        BS_LOG_E("core", "%s", error);
    }
    free(error);
}

void bs_core_save_grid_prefs(bs_core *core, const char *grid, bs_grid_prefs prefs)
{
    char *error = NULL;
    if (!bs_state_save_grid_prefs(core->catalog, grid, prefs, &error)) {
        BS_LOG_E("core", "%s", error);
        free(error);
    }
}

void bs_core_play(bs_core *core, const bs_subject *subject, bool from_start)
{
    bs_playback_play(core, core->playback, subject, from_start);
}

void bs_core_data_changed(bs_core *core, unsigned changes) { notify_data_changed(core, changes); }
uint64_t bs_core_reload_count(const bs_core *core) { return core->reloads; }
bool bs_core_change_while_hidden(const bs_core *core) { return core->change_while_hidden; }
bs_playback *bs_core_playback(const bs_core *core) { return core->playback; }

/* ---- Lifecycle -------------------------------------------------------------- */

static int64_t monotonic_now(const bs_core *core) { return core->ports->clock->monotonic_ms(core->ports->clock->self); }
static int64_t wall_now(const bs_core *core) { return core->ports->clock->wall_ms(core->ports->clock->self); }

static bs_sync_runner *new_sync_runner(bs_core *core);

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

/* The last bs_core_id handed out. Atomic: the CLI may open a core off the
 * main thread. */
static _Atomic uint64_t last_core_id;

uint64_t bs_core_id(const bs_core *core) { return core ? core->id : 0; }

bs_core *bs_core_open(const bs_core_init *init, bs_diags *diags)
{
    bs_core *core = bs_xcalloc(1, sizeof *core);
    core->id = atomic_fetch_add(&last_core_id, 1) + 1;
    core->config = init->config;
    core->ports = init->ports;
    core->playback = bs_playback_new();
    core->notices = bs_notices_new();
    core->checks = bs_bg_checks_new();
    core->first_retry_due_ms = -1;
    bs_edge_scroll_init(&core->edge);
    bs_model_clear(&core->model);
    core->mapper = make_mapper(core, init);
    core->pad = bs_pad_mapper_new();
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
    core->search_stale = true; /* the first build starts on the first tick */
    /* Home is the start screen. It shows the local catalog at once; the
     * startup sync then brings it up to date. With nothing ever synced
     * (the first launch, or the cache deleted) there is nothing to draw it
     * from: "Getting your library…" until Movies and the Series list are
     * in. */
    core->rail.current = BS_RAIL_HOME;
    int64_t ignored;
    core->first_launch = !bs_catalog_last_sync(core->catalog, "radarr", &ignored) &&
                         !bs_catalog_last_sync(core->catalog, "sonarr", &ignored);
    if (core->first_launch) {
        push_screen(core, BS_SCREEN_library_wait, NULL);
        BS_LOG_I("core", "first launch: getting the library");
    } else {
        push_screen(core, BS_SCREEN_home, NULL);
        bs_core_rail_if_nothing_to_focus(core);
    }
    core->sync = new_sync_runner(core);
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

void bs_core_closing(bs_core *core)
{
    if (!core)
        return;
    bs_playback_close(core, core->playback);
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
    bs_pad_mapper_free(core->pad);
    bs_notices_free(core->notices);
    bs_bg_checks_free(core->checks);
    bs_sync_runner_free(core->sync);
    free(core->sync_error[0]);
    free(core->sync_error[1]);
    free(core->sync_outcome);
    /* After the screens have left: Search dropped its own reference. */
    bs_search_builder_free(core->search_builder);
    bs_search_index_free(core->search_index);
    bs_model_clear(&core->model);
    sqlite3_close(core->catalog);
    free(core);
}

/* ---- Inputs ----------------------------------------------------------------- */

/* ---- The keys overlay (Windows ticket 36) ----
 * Opened by show_help over any screen (the stack is left alone, so the
 * screen beneath keeps its state); closed by show_help, Back, a click, or
 * BS_HELP_TIMEOUT_MS after the last input, timed on the Clock. */
static void help_touch(bs_core *core) { core->help_due_ms = monotonic_now(core) + BS_HELP_TIMEOUT_MS; }

static void help_set(bs_core *core, bool open)
{
    if (core->help_open == open)
        return;
    core->help_open = open;
    core->help_due_ms = -1;
    if (open)
        help_touch(core);
    core->model_dirty = true;
    BS_LOG_D("core", "keys overlay %s", open ? "open" : "closed");
}

bool bs_core_help_shown(const bs_core *core) { return core->help_open; }

void bs_core_help_input(bs_core *core, bool close)
{
    if (!core->help_open)
        return;
    if (close)
        help_set(core, false);
    else
        help_touch(core);
}

/* A press or repeat while the overlay is open: it takes them all. Back
 * and show_help close it. A press is remembered so its release, which may
 * come after the overlay closed, never reaches the screen beneath; a key
 * held from before keeps its release (a scrub in playback ends). */
static void help_on_action(bs_core *core, const bs_action_event *event)
{
    bs_action a = event->action;
    if (event->phase == BS_ACTION_PRESS)
        core->help_swallowed[a] = true;
    if (event->phase == BS_ACTION_PRESS && (a == BS_ACTION_BACK || a == BS_ACTION_SHOW_HELP))
        help_set(core, false);
    else
        help_touch(core);
}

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
    char *key = subject.key ? bs_xstrdup(subject.key) : NULL; /* NULL: nothing focused (Refresh catalog on Home) */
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

/* Whether something took the press; a release, or a press nothing wants,
 * is false. */
static bool dispatch_action(bs_core *core, const bs_action_event *event)
{
    /* Fullscreen or a window (Windows ticket 34): the loop's to carry out,
     * on any screen, playback and the Error page included, but never while
     * text is typed (a key remapped from F would otherwise act in Search). */
    if (event->phase != BS_ACTION_RELEASE)
        core->taken_by = "not handled";
    if (event->action == BS_ACTION_TOGGLE_FULLSCREEN) {
        core->taken_by = "the fullscreen toggle";
        if (event->phase == BS_ACTION_PRESS && !bs_core_model(core)->wants_text) {
            core->fullscreen_toggles++;
            core->model_dirty = true;
        }
        if (core->help_open && event->phase != BS_ACTION_RELEASE)
            help_touch(core);
        return true;
    }
    /* The keys overlay (Windows ticket 36) takes everything first, on any
     * screen. The Input Mapper keeps a show_help key that types (?) out
     * of Search's text, so here it always opens. */
    if (event->phase == BS_ACTION_RELEASE && core->help_swallowed[event->action]) {
        core->help_swallowed[event->action] = false;
        return false;
    }
    if (core->help_open && event->phase != BS_ACTION_RELEASE) {
        core->taken_by = "the keys overlay";
        help_on_action(core, event);
        return true;
    }
    if (event->action == BS_ACTION_SHOW_HELP) {
        core->taken_by = "the keys overlay";
        if (event->phase == BS_ACTION_PRESS) {
            help_set(core, true);
        }
        return true;
    }
    if (event->phase == BS_ACTION_RELEASE) {
        /* Only a screen that asks for releases sees them (action.h). */
        bs_screen *top = top_screen(core);
        if (top && ops_of(top)->wants_releases && ops_of(top)->on_action(core, top, event))
            core->model_dirty = true;
        return false;
    }
    if (bs_rail_on_action_before(core, &core->rail, event)) {
        core->taken_by = "the rail";
        core->model_dirty = true;
        return true;
    }
    bs_screen *screen = top_screen(core);
    if (screen)
        core->taken_by = ops_of(screen)->name;
    if (screen && ops_of(screen)->on_action && ops_of(screen)->on_action(core, screen, event)) {
        core->model_dirty = true;
        return true;
    }
    core->taken_by = "not handled";
    /* Back goes up one level; the screen below kept its own state, so focus
     * is back where it was. Only a section's root has the rail beside it. */
    if (event->action == BS_ACTION_BACK && core->screen_count > 1) {
        core->taken_by = "Back: up a screen";
        pop_screen(core, true);
        return true;
    }
    if (event->action == BS_ACTION_MENU && open_menu(core))
        return true;
    if (bs_rail_on_action_declined(core, &core->rail, event)) {
        core->model_dirty = true;
        return true;
    }
    /* "/" from anywhere: no screen wanted it (playback and overlays do), so
     * open the Search section; Back there comes back to this section
     * (Windows ticket 54). Only where there is a rail to open it from: never
     * away from the Error page or "Getting your library…". `home` (a
     * remote's Home key) opens the Home section the same way (CS-4). */
    if ((event->action == BS_ACTION_SEARCH || event->action == BS_ACTION_HOME) && !bs_core_overlay_on_top(core) &&
        bs_core_rail_present(core)) {
        if (event->action == BS_ACTION_SEARCH) {
            bs_rail_open_search(core, &core->rail);
        } else {
            core->rail.search_back = false; /* as opening a section from the rail does */
            bs_rail_select(core, &core->rail, BS_RAIL_HOME);
        }
        core->model_dirty = true;
        return true;
    }
    BS_LOG_D("core", "action %s not handled", bs_action_name(event->action));
    return false;
}

void bs_core_on_action(bs_core *core, const bs_action_event *event)
{
    bool was_auto = core->rail_auto;
    if (event->phase != BS_ACTION_RELEASE)
        core->rail_auto = false; /* the Household is driving now */
    bool handled = dispatch_action(core, event);
    if (event->phase == BS_ACTION_RELEASE)
        return;
    /* A key, the pad or the wheel that something took: the edge scroll
     * stops (ticket 47) and the Household is driving the rail. A press
     * nothing handles (Shift alone) does neither: it must not stop focus
     * moving into a Home the first sync fills. */
    if (handled)
        bs_edge_scroll_stop(&core->edge, true);
    else
        core->rail_auto = was_auto;
    /* Select on the current rail entry, Back from a page onto an empty
     * Home, and every other press that can leave the root with nothing
     * focused: the rail takes focus (CS-5). */
    bs_core_rail_if_nothing_to_focus(core);
}

/* ---- Raw input -------------------------------------------------------------- */

static void emit_to_core(void *user, const bs_action_event *event) { bs_core_on_action(user, event); }

static bs_input_context input_context(bs_core *core)
{
    const bs_screen_model *m = bs_core_model(core);
    bs_input_context ctx = {.text_mode = m->wants_text,
                            .error_page = core->screen_count && (bs_core_top_kind(core) == BS_SCREEN_error_page ||
                                                                bs_core_top_kind(core) == BS_SCREEN_library_wait)};
    /* "16/s after 2 s in grids and Episode lists": the focused section's
     * kind decides, so Search's results grid counts and a page's buttons,
     * tabs or the on-screen keyboard don't. */
    if (!m->overlay.active && m->focus.section >= 0 && (size_t)m->focus.section < m->section_count) {
        bs_section_kind kind = m->sections[m->focus.section].kind;
        ctx.fast_repeat = kind == BS_SECTION_GRID || kind == BS_SECTION_EPISODE_LIST;
    }
    return ctx;
}

/* Windows ticket 56: the first key of each playback, at debug, with the
 * session's state then, what the Input Mapper made of it and what took
 * the Action ("the first Escape didn't stop it" on winbox). Ticket
 * 66: the first key that maps to an Action; a modifier alone (the Alt a
 * run sheet taps to take the foreground) or an unbound key leaves the
 * line to the next key. */
static bool first_key_bound(const bs_core *core)
{
    bs_action action = BS_ACTION_COUNT;
    bs_input_mapper_last_key(core->mapper, &action);
    return action != BS_ACTION_COUNT && action != BS_ACTION_FAST_MODIFIER;
}

static void log_first_key(bs_core *core, const bs_raw_key *key, const char *state)
{
    bs_action action = BS_ACTION_COUNT;
    const char *what = bs_input_mapper_last_key(core->mapper, &action);
    const char *note = bs_playback_input_note(core->playback);
    char taken[160] = "";
    if (core->taken_by)
        snprintf(taken, sizeof taken, "; taken by %s%s%s", core->taken_by, note ? ": " : "", note ? note : "");
    BS_LOG_D("input", "first key of this playback (%s): \"%s\" (code %d) -> %s, %s%s", state, key->name ? key->name : "",
             key->kernel_code, bs_action_name(action), what, taken);
}

void bs_core_first_key_now(bs_core *core)
{
    if (!core->first_key.pending || !first_key_bound(core))
        return;
    core->first_key.pending = false;
    log_first_key(core, core->first_key.key, core->first_key.state);
}

void bs_core_on_key(bs_core *core, const bs_raw_key *key)
{
    bool first = key->down && bs_playback_first_key(core, core->playback, core->first_key.state,
                                                    sizeof core->first_key.state);
    if (first)
        core->taken_by = NULL;
    bs_input_context ctx = input_context(core);
    /* Search's Backspace (Windows ticket 54): a character off, at the OS
     * repeat; never Back. */
    const char *edit = bs_input_text_edit(key, &ctx);
    if (edit) {
        if (first)
            bs_playback_first_key_again(core->playback);
        bs_core_on_text(core, edit);
        return;
    }
    core->first_key.pending = first;
    core->first_key.key = key;
    bs_input_mapper_on_key(core->mapper, key, monotonic_now(core), &ctx, emit_to_core, core);
    bool pending = core->first_key.pending;
    core->first_key.pending = false;
    if (!pending)
        return; /* not the first key, or logged while its press was handled */
    /* Not bound, so no Action ran and this is still the same session. */
    if (first_key_bound(core))
        log_first_key(core, key, core->first_key.state);
    else
        bs_playback_first_key_again(core->playback);
}

void bs_core_release_keys(bs_core *core)
{
    bs_input_mapper_release_keys(core->mapper, emit_to_core, core);
}

void bs_core_on_held_action(bs_core *core, const char *source, bs_action action, bool down)
{
    bs_input_mapper_on_held(core->mapper, source, action, down, monotonic_now(core), emit_to_core, core);
}

void bs_core_on_held_action_watched(bs_core *core, const char *source, bs_action action)
{
    bs_input_mapper_on_held_watched(core->mapper, source, action, monotonic_now(core), emit_to_core, core);
}

void bs_core_on_text(bs_core *core, const char *utf8)
{
    const bs_screen *content = bs_core_content_screen(core);
    if (core->help_open) {
        help_touch(core); /* nothing types under the keys overlay */
        return;
    }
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

void bs_core_on_display_gone(bs_core *core, const char *name)
{
    if (bs_playback_on_display_gone(core, core->playback, name ? name : ""))
        core->model_dirty = true;
}

void bs_core_on_display_back(bs_core *core, const char *name)
{
    if (bs_playback_on_display_back(core, core->playback, name ? name : ""))
        core->model_dirty = true;
}

void bs_core_on_display_mode_changed(bs_core *core, const char *name, const bs_display_mode *mode)
{
    if (mode && bs_playback_on_display_mode_changed(core, core->playback, name ? name : "", mode))
        core->model_dirty = true;
}

/* ---- The Search Index -------------------------------------------------------- */

/* A build to start or carry on, and nothing holds it back: a film starting,
 * in its hold or playing holds it, as it holds a sync (ADR 0008). */
static bool search_work_pending(const bs_core *core)
{
    return core->config && core->catalog && !bs_playback_holds_sync(core->playback) &&
           (core->search_builder || (core->search_stale && monotonic_now(core) >= core->search_retry_ms));
}

/* A build that failed (a catalog read error) waits before the next try, on
 * a deadline rather than a spin (ADR 0004); -1 = none waiting. */
static int64_t search_retry_deadline(const bs_core *core)
{
    if (!core->config || !core->catalog || bs_playback_holds_sync(core->playback) || core->search_builder ||
        !core->search_stale || monotonic_now(core) >= core->search_retry_ms)
        return -1;
    return core->search_retry_ms;
}

/* After a build: on a failed read, the old index is kept (a partial one is
 * used only when there is none), and the build is tried again later
 * (Codex R2D4). True when `index` should be swapped in. */
static bool search_build_ended(bs_core *core, bs_search_index *index, bool failed)
{
    if (!failed)
        return true;
    core->search_stale = true;
    core->search_retry_ms = monotonic_now(core) + BS_SEARCH_INDEX_RETRY_MS;
    BS_LOG_W("search", "the Search Index build failed; %s, trying again in %d s",
             core->search_index ? "keeping the last one" : "using what was read", BS_SEARCH_INDEX_RETRY_MS / 1000);
    if (core->search_index) {
        bs_search_index_free(index);
        return false;
    }
    return true;
}

static void search_index_swap(bs_core *core, bs_search_index *index)
{
    bs_search_index *old = core->search_index;
    core->search_index = index;
    core->search_generation++;
    bs_search_index_free(old); /* Search holds its own reference until it moves over */
    core->model_dirty = true;  /* a Search on screen re-runs its query */
}

/* One slice, last in bs_core_tick (so a startup sync answered inside its
 * start and the rebuild it causes land in the same tick). */
static void search_index_tick(bs_core *core)
{
    if (!search_work_pending(core))
        return;
    if (core->search_stale && core->search_builder) { /* the catalog moved under it: start over */
        bs_search_builder_free(core->search_builder);
        core->search_builder = NULL;
    }
    if (!core->search_builder) {
        core->search_builder = bs_search_builder_new();
        core->search_stale = false;
    }
    if (bs_search_builder_step(core->search_builder, core->catalog, BS_SEARCH_INDEX_SLICE_TITLES))
        return;
    bool failed = bs_search_builder_failed(core->search_builder);
    bs_search_index *index = bs_search_builder_finish(core->search_builder);
    core->search_builder = NULL;
    if (search_build_ended(core, index, failed))
        search_index_swap(core, index);
}

bs_search_index *bs_core_search_index(bs_core *core)
{
    if (core->search_index)
        return core->search_index;
    /* Search was reached and typed in before the first idle build ended (or
     * before the first tick): finish it now. A build the catalog moved under
     * is started over, whole. */
    int64_t t0 = monotonic_now(core);
    if (!core->search_builder || core->search_stale) {
        bs_search_builder_free(core->search_builder);
        core->search_builder = bs_search_builder_new();
    }
    core->search_stale = false;
    while (bs_search_builder_step(core->search_builder, core->catalog, 1 << 20))
        ;
    bool failed = bs_search_builder_failed(core->search_builder);
    bs_search_index *index = bs_search_builder_finish(core->search_builder);
    core->search_builder = NULL;
    search_build_ended(core, index, failed); /* there is no index yet, so it is swapped in */
    search_index_swap(core, index);
    BS_LOG_I("search", "Search Index built on demand: %zu Titles in %lld ms", bs_search_index_title_count(index),
             (long long)(monotonic_now(core) - t0));
    return index;
}

bs_search_index *bs_core_search_index_ready(const bs_core *core) { return core->search_index; }
uint64_t bs_core_search_index_generation(const bs_core *core) { return core->search_generation; }

void bs_core_on_not_presenting(bs_core *core, const char *why)
{
    if (bs_playback_on_not_presenting(core, core->playback, why ? why : "not presenting"))
        core->model_dirty = true;
}

void bs_core_on_presenting(bs_core *core)
{
    if (bs_playback_on_presenting(core, core->playback))
        core->model_dirty = true;
}

/* ---- Time ------------------------------------------------------------------- */

static int64_t earliest(int64_t a, int64_t b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

/* When a check is next due on either source (now, for one waiting to
 * start), and the first launch's retry. */
static int64_t checks_deadline(const bs_core *core)
{
    if (!core->config)
        return -1; /* error mode: no stores, no syncs */
    if (!core->sync)
        return -1;
    bool hold = bs_playback_holds_sync(core->playback); /* a film is on: syncs wait (sync_runner.h) */
    return earliest(core->first_retry_due_ms, bs_sync_runner_next_deadline_ms(core->sync, hold));
}

/* Codex KS01: what a screen shows can change with only time passing (a
 * Missing card's grace period ending, an Unaired Episode's air time). Each
 * such screen gives the wall time of its next change; this is the earliest
 * one. A screen already stale for it (hidden, or parked) reloads as it is
 * shown again, so it is left out: its passed time would wake the loop over
 * and over. */
static int64_t screen_change_ms(const bs_screen *screen)
{
    const bs_screen_ops *ops = ops_of(screen);
    if (!ops->next_change_ms || !(ops->reloads_on & BS_CHANGE_CLOCK) || (screen->stale & BS_CHANGE_CLOCK))
        return -1;
    return ops->next_change_ms(screen);
}

static int64_t clock_change_ms(const bs_core *core)
{
    int64_t next = -1;
    for (size_t i = 0; i < core->screen_count; i++)
        next = earliest(next, screen_change_ms(&core->screens[i]));
    for (int k = 0; k < BS_SCREEN_KIND_COUNT; k++)
        if (core->is_parked[k])
            next = earliest(next, screen_change_ms(&core->parked[k]));
    return next;
}

/* The wall time is checked again when the deadline comes, so a wall clock
 * that jumped (back) costs one wake, never a reload too early; one that
 * jumped forward is noticed at the next wake. */
static void clock_tick(bs_core *core)
{
    int64_t at = clock_change_ms(core);
    if (at >= 0 && wall_now(core) >= at)
        notify_data_changed(core, BS_CHANGE_CLOCK);
}

int64_t bs_core_next_deadline_ms(const bs_core *core)
{
    int64_t next = earliest(checks_deadline(core), bs_playback_next_deadline_ms(core->playback));
    next = earliest(next, bs_notices_next_deadline_ms(core->notices));
    next = earliest(next, bs_input_mapper_next_deadline_ms(core->mapper));
    if (core->help_open)
        next = earliest(next, core->help_due_ms);
    next = earliest(next, bs_edge_scroll_deadline(&core->edge));
    int64_t change = clock_change_ms(core); /* wall time, turned into the monotonic one */
    if (change >= 0) {
        int64_t wait = change - wall_now(core);
        next = earliest(next, monotonic_now(core) + (wait > 0 ? wait : 0));
    }
    next = earliest(next, search_retry_deadline(core));
    /* A check to start, or a Search Index slice to run: tick again at once. */
    return core->checks_due || search_work_pending(core) ? monotonic_now(core) : next;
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
        notify_data_changed(core, BS_CHANGE_NOTICES); /* the Notices page reloads (CS-10) */
    }
    free(sentence);
    notices_sync(core);
}

void bs_core_notice_clear(bs_core *core, const char *key)
{
    if (bs_notices_clear(core->notices, key)) {
        BS_LOG_I("notice", "cleared %s", key);
        core->model_dirty = true;
        notify_data_changed(core, BS_CHANGE_NOTICES); /* the Notices page reloads (CS-10) */
    }
    notices_sync(core);
}

void bs_core_notice_dismiss(bs_core *core, const char *key)
{
    if (bs_notices_dismiss(core->notices, key)) {
        core->model_dirty = true;
        notify_data_changed(core, BS_CHANGE_NOTICES); /* the Notices page reloads */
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

/* ---- Catalog Sync (sync_runner.c) -------------------------------------------- */

static void first_launch_progress(bs_core *core);

static uint64_t sync_request_ids(void *ctx, size_t count)
{
    (void)ctx;
    uint64_t first = next_request_id + 1;
    next_request_id += count;
    return first;
}
static void sync_data_changed(void *ctx) { notify_data_changed(ctx, BS_CHANGE_TITLES); }
static void sync_schedule_changed(void *ctx) { ((bs_core *)ctx)->model_dirty = true; }
static void sync_source_problem(void *ctx, bs_source_kind kind, const char *reason)
{
    bs_core *core = ctx;
    free(core->sync_error[kind]);
    core->sync_error[kind] = bs_xstrdup(reason);
    bs_core_source_problem(ctx, kind, reason);
}
static void sync_source_recovered(void *ctx, bs_source_kind kind) { bs_core_source_recovered(ctx, kind); }
static void sync_source_empty(void *ctx, bs_source_kind kind) { bs_core_source_empty(ctx, kind); }
static void sync_source_partial(void *ctx, bs_source_kind kind, size_t failed, const char *reason)
{
    bs_core_source_partial(ctx, kind, failed, reason);
}
static void sync_source_synced(void *ctx, bs_source_kind kind)
{
    bs_core *core = ctx;
    core->synced[kind] = true;
    free(core->sync_error[kind]);
    core->sync_error[kind] = NULL;
    bs_bg_checks_on_synced(core, core->checks, kind);
}
static void sync_first_step(void *ctx) { first_launch_progress(ctx); }

/* At open: each source's first check starts on the first tick. */
static bs_sync_runner *new_sync_runner(bs_core *core)
{
    return bs_sync_runner_new(core->catalog, core->config, core->ports,
                              &(bs_sync_runner_callbacks){.ctx = core,
                                                          .request_ids = sync_request_ids,
                                                          .data_changed = sync_data_changed,
                                                          .schedule_changed = sync_schedule_changed,
                                                          .source_problem = sync_source_problem,
                                                          .source_recovered = sync_source_recovered,
                                                          .source_empty = sync_source_empty,
                                                          .source_partial = sync_source_partial,
                                                          .source_synced = sync_source_synced,
                                                          .first_step = sync_first_step});
}

void bs_core_refresh_catalog(bs_core *core)
{
    if (!core->config)
        return;
    BS_LOG_I("sync", "Refresh catalog: a full sweep of both sources");
    bs_sync_runner_refresh(core->sync);
    core->model_dirty = true;
}

/* ---- First launch ---------------------------------------------------------------- */

/* Swaps the root (the library_wait screen) for Home in place, so an overlay
 * over it (Exit confirm) stays where it is. */
static void replace_root_with_home(bs_core *core)
{
    bs_screen *root = &core->screens[0];
    if (ops_of(root)->leave)
        ops_of(root)->leave(core, root);
    *root = (bs_screen){.kind = BS_SCREEN_home};
    ops_of(root)->enter(core, root, NULL);
    core->rail.current = BS_RAIL_HOME;
    core->model_dirty = true;
    bs_core_rail_if_nothing_to_focus(core);
}

/* After each source's first step (Radarr's Movies, Sonarr's Series list)
 * either came in or failed: Home once each has settled and one is in, the
 * failed variant when neither is. Home waits for Sonarr's Episodes too
 * when there are no Movies, so it never says "Nothing to watch yet" just
 * because the Episodes are still coming. */
static void first_launch_progress(bs_core *core)
{
    if (!core->first_launch || !core->screen_count || core->screens[0].kind != BS_SCREEN_library_wait)
        return;
    bs_sync_source_status sonarr = bs_sync_runner_status(core->sync, BS_SONARR),
                          radarr = bs_sync_runner_status(core->sync, BS_RADARR);
    if ((!sonarr.first_in && !sonarr.first_failed) || (!radarr.first_in && !radarr.first_failed))
        return; /* still waiting for one */
    if (!sonarr.first_in && !radarr.first_in) {
        const char *reasons[2] = {radarr.first_error ? radarr.first_error : "Radarr didn't answer.",
                                  sonarr.first_error ? sonarr.first_error : "Sonarr didn't answer."};
        bs_library_wait_set_failed(&core->screens[0], reasons, 2);
        core->first_retry_due_ms = monotonic_now(core) + BS_FIRST_LAUNCH_RETRY_MS;
        core->model_dirty = true;
        BS_LOG_W("core", "first launch: neither source answered; trying again in %d s", BS_FIRST_LAUNCH_RETRY_MS / 1000);
        return;
    }
    if (sonarr.first_in && sonarr.running && !bs_library_has_movies(core->catalog))
        return; /* only Series to show, and their Episodes are still coming */
    core->first_launch = false;
    core->first_retry_due_ms = -1;
    BS_LOG_I("core", "first launch: the library is in, showing Home");
    replace_root_with_home(core);
}

/* The failed variant's retry: a light sync of each source that hasn't
 * answered (they're idle: both failed). */
static void first_launch_retry(bs_core *core)
{
    core->first_retry_due_ms = -1;
    bs_sync_runner_retry_first(core->sync);
}

void bs_core_on_http_response(bs_core *core, uint64_t id, bs_http_response *response)
{
    if (core->sync && bs_sync_runner_on_http(core->sync, id, response, bs_playback_holds_sync(core->playback)))
        return;
    if (bs_bg_checks_on_http(core, core->checks, id, response))
        return;
    BS_LOG_D("core", "HTTP answer %llu ignored: nothing is waiting for it", (unsigned long long)id);
}

void bs_core_on_fs_result(bs_core *core, uint64_t id, const bs_fs_probe_result *result)
{
    if (bs_playback_on_fs_result(core, core->playback, id, result)) { /* Play's start check (ticket 21) */
        core->model_dirty = true;
        return;
    }
    if (bs_bg_checks_on_fs(core, core->checks, id, result))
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
    if (core->config) {
        if (core->first_retry_due_ms >= 0 && now >= core->first_retry_due_ms)
            first_launch_retry(core);
        bs_sync_runner_tick(core->sync, bs_playback_holds_sync(core->playback));
    }
    if (bs_playback_tick(core, core->playback, now))
        core->model_dirty = true;
    if (core->help_open && now >= core->help_due_ms)
        help_set(core, false); /* no input for BS_HELP_TIMEOUT_MS */
    bs_edge_scroll_tick(core, &core->edge, now);
    clock_tick(core);
    search_index_tick(core);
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
    core->model.fullscreen_toggles = core->fullscreen_toggles;
    core->model.focus_by_pointer = core->edge.pointer_focus; /* Windows ticket 47 */
    core->model.display_gone = bs_playback_display_lost(core->playback); /* ticket 17 */
    if (core->config)
        core->model.accent = core->config->ui.accent; /* Windows ticket 33 */
    for (size_t i = 0; i < bs_notices_count(core->notices); i++)
        bs_model_add_notice(&core->model, bs_notices_key_at(core->notices, i), bs_notices_sentence_at(core->notices, i));
    bs_model_set_toast(&core->model, bs_notices_toast(core->notices));
    {
        const bs_screen *content_screen = bs_core_content_screen(core);
        core->model.wants_text = content_screen && ops_of(content_screen)->on_text && !bs_core_overlay_on_top(core);
        if (core->help_open) {
            bs_help_context context = BS_HELP_IN_BROWSE;
            if (content_screen && content_screen->kind == BS_SCREEN_playback)
                context = BS_HELP_IN_PLAYBACK;
            else if (content_screen && (content_screen->kind == BS_SCREEN_error_page ||
                                        content_screen->kind == BS_SCREEN_library_wait))
                context = BS_HELP_IN_ERROR_PAGE;
            else if (core->model.wants_text)
                context = BS_HELP_IN_TEXT;
            bs_help_build(core->mapper, context, &core->model.help);
            core->model.wants_text = false; /* its keys close it; nothing types beneath */
        }
    }
    core->model.next_deadline_ms = bs_core_next_deadline_ms(core);
    core->model.revision = ++model_revision;
    core->model_dirty = false;
    return &core->model;
}

/* ---- For screens ---------------------------------------------------------------- */

sqlite3 *bs_core_library_db(const bs_core *core) { return core->catalog; }

/* ---- For --bench ------------------------------------------------------------------ */

uint64_t bs_core_household_writes(const bs_core *core) { return core ? core->household_writes : 0; }

bool bs_core_sync_ok(bs_core *core, const char **why)
{
    free(core->sync_outcome);
    core->sync_outcome = NULL;
    if (!core->config) {
        core->sync_outcome = bs_xstrdup("the stores didn't open, so nothing was synced (the Error page).");
    } else {
        const bs_source_kind kinds[] = {BS_SONARR, BS_RADARR};
        for (size_t i = 0; i < 2 && !core->sync_outcome; i++) {
            bs_source_kind k = kinds[i];
            if (core->sync_error[k])
                core->sync_outcome = bs_xasprintf("%s: %s", bs_source_name(k), core->sync_error[k]);
            else if (!core->synced[k])
                core->sync_outcome = bs_xasprintf("%s: no sync was stored.", bs_source_name(k));
        }
    }
    if (why)
        *why = core->sync_outcome;
    return !core->sync_outcome;
}

bool bs_core_grid_saved(bs_core *core, const char *grid, bool *az, const char **sort_label, bool *unwatched_only)
{
    if (!core || !core->catalog)
        return false;
    bs_grid_prefs prefs = bs_library_grid_prefs(core->catalog, grid);
    *az = prefs.sort == BS_SORT_AZ;
    *sort_label = bs_grid_sort_label(prefs.sort);
    *unwatched_only = prefs.unwatched_only;
    return true;
}
const bs_config *bs_core_config(const bs_core *core) { return core->config; }
const bs_ports *bs_core_ports(const bs_core *core) { return core->ports; }
bs_path_style bs_core_path_style(const bs_core *core) { return core->ports->fs->path_style; }
char *bs_core_shown_path(const bs_core *core, const char *path)
{
    return bs_path_display(bs_core_path_style(core), path);
}
int64_t bs_core_wall_ms(const bs_core *core) { return wall_now(core); }

const bs_screen *bs_core_content_screen(const bs_core *core)
{
    for (size_t i = core->screen_count; i-- > 0;)
        if (!ops_of(&core->screens[i])->overlay)
            return &core->screens[i];
    return NULL;
}

/* ---- For the pad and the mouse (device_input.c, ticket 23) ------------------------ */

bs_screen *bs_core_top_screen(bs_core *core) { return top_screen(core); }
bs_rail *bs_core_rail(bs_core *core) { return &core->rail; }
bs_edge_scroll *bs_core_edge_scroll(bs_core *core) { return &core->edge; }
bs_pad_mapper *bs_core_pad_mapper(bs_core *core) { return core->pad; }
void bs_core_model_changed(bs_core *core) { core->model_dirty = true; }
bs_wheel_gesture *bs_core_wheel_gesture(bs_core *core) { return &core->wheel; }
