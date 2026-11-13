#include "core/background_checks.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/fs_errors.h"
#include "core/log.h"
#include "core/path_map.h"
#include "core/sources/radarr.h"
#include "core/sources/sample_files.h"
#include "core/sources/sonarr.h"
#include "core/store/catalog.h"
#include "core/timefmt.h"
#include "core/tunables.h"
#include "core/util.h"

/* ---- The Notice for a Catalog Source that can't be used --------------------- */

void bs_core_source_problem(bs_core *core, bs_source_kind kind, const char *reason)
{
    char *key = bs_xasprintf("source:%s", bs_source_key(kind));
    /* Only the first failure raises it (a later one changes nothing, so a
     * retry doesn't toast again); it clears on the next good sync. */
    if (!bs_core_notice_sentence(core, key)) {
        int64_t last = 0;
        sqlite3 *db = bs_core_library_db(core);
        if (db && bs_catalog_last_sync(db, bs_source_key(kind), &last)) {
            char age[48];
            bs_format_age(bs_core_wall_ms(core) - last, age, sizeof age);
            bs_core_notice_raise(core, key, "Can't reach %s. Showing your library as of %s. %s", bs_source_name(kind), age,
                                 reason);
        } else {
            bs_core_notice_raise(core, key, "%s", reason);
        }
    }
    free(key);
}

void bs_core_source_empty(bs_core *core, bs_source_kind kind)
{
    char *key = bs_xasprintf("source:%s", bs_source_key(kind));
    if (!bs_core_notice_sentence(core, key)) {
        const char *titles = kind == BS_SONARR ? "Series" : "Movies";
        int64_t last = 0;
        sqlite3 *db = bs_core_library_db(core);
        if (db && bs_catalog_last_sync(db, bs_source_key(kind), &last)) {
            char age[48];
            bs_format_age(bs_core_wall_ms(core) - last, age, sizeof age);
            bs_core_notice_raise(core, key,
                                 "%s says it has no %s. Showing your library as of %s. If it says the same at the "
                                 "next check, bigscreen will show none.",
                                 bs_source_name(kind), titles, age);
        } else {
            bs_core_notice_raise(core, key,
                                 "%s says it has no %s. If it says the same at the next check, bigscreen will "
                                 "show none.",
                                 bs_source_name(kind), titles);
        }
    }
    free(key);
}

void bs_core_source_recovered(bs_core *core, bs_source_kind kind)
{
    char *key = bs_xasprintf("source:%s", bs_source_key(kind));
    bs_core_notice_clear(core, key);
    free(key);
}

/* ---- State ------------------------------------------------------------------- */

typedef enum step {
    STEP_IDLE,
    STEP_STATUS,
    STEP_FOLDERS,
    STEP_SERIES,    /* Sonarr: /series asked */
    STEP_EPISODES,  /* Sonarr: /episodefile asked for the next candidate */
    STEP_WAIT_SYNC, /* Radarr: folders known, waiting for the first good sync */
    STEP_DONE,
} step;

typedef struct run {
    bs_source_kind kind;
    step step;
    uint64_t request; /* the HTTP request in flight; 0 = none */
    bs_root_folders folders;
    bs_sample_files samples;
    bs_sample_candidates candidates;
    size_t next_candidate;
    bool synced; /* Radarr: its catalog is stored */
} run;

typedef struct probe {
    uint64_t id;
    bs_source_kind kind;
    size_t folder;
    char *mapped;     /* the Media Share path being opened */
    char *share_root; /* the [[path_map]] rule's `to` */
} probe;

struct bs_bg_checks {
    bool started;
    run runs[2]; /* Sonarr, Radarr */
    probe *probes;
    size_t probe_count;
};

bs_bg_checks *bs_bg_checks_new(void) { return bs_xcalloc(1, sizeof(bs_bg_checks)); }

static void run_reset(run *r)
{
    bs_root_folders_clear(&r->folders);
    bs_sample_files_clear(&r->samples);
    free(r->candidates.items);
    r->candidates = (bs_sample_candidates){0};
}

static void probe_free(probe *p)
{
    free(p->mapped);
    free(p->share_root);
}

void bs_bg_checks_free(bs_bg_checks *checks)
{
    if (!checks)
        return;
    for (int i = 0; i < 2; i++)
        run_reset(&checks->runs[i]);
    for (size_t i = 0; i < checks->probe_count; i++)
        probe_free(&checks->probes[i]);
    free(checks->probes);
    free(checks);
}

static bs_source_client client_of(const bs_core *core, bs_source_kind kind)
{
    const bs_config *config = bs_core_config(core);
    return kind == BS_SONARR ? bs_sonarr_client(NULL, &config->sonarr) : bs_radarr_client(NULL, &config->radarr);
}

static bs_source_scope scope_of(bs_source_kind kind) { return kind == BS_SONARR ? BS_SOURCE_SONARR : BS_SOURCE_RADARR; }

/* ---- Asking ----------------------------------------------------------------------- */

static const char *path_of(const run *r)
{
    switch (r->step) {
    case STEP_STATUS:
        return bs_path_system_status;
    case STEP_FOLDERS:
        return bs_path_root_folders;
    default:
        return "";
    }
}

static void finish(run *r) { r->step = STEP_DONE; }

/* Starts `path` for the run, now in step `next`. */
static void ask(bs_core *core, run *r, step next, const char *path)
{
    const bs_http_port *http = bs_core_ports(core)->http;
    if (!http || !http->start) {
        finish(r);
        return;
    }
    bs_source_client c = client_of(core, r->kind);
    char *url = bs_source_url(&c, path);
    r->step = next;
    r->request = bs_core_next_request_id(core); /* before start: the answer may come inside it */
    http->start(http->self, &(bs_http_request){.url = url, .api_key = c.config->api_key, .timeout_ms = BS_HTTP_TIMEOUT_MS},
                r->request);
    free(url);
}

/* ---- Sample files -------------------------------------------------------------- */

static void probe_result(bs_core *core, const probe *p, const bs_fs_probe_result *r);

static void start_probe(bs_core *core, bs_bg_checks *checks, run *r, size_t folder, const char *mapped,
                        const char *share_root)
{
    const bs_fs_port *fs = bs_core_ports(core)->fs;
    probe p = {.id = bs_core_next_request_id(core),
               .kind = r->kind,
               .folder = folder,
               .mapped = bs_xstrdup(mapped),
               .share_root = bs_xstrdup(share_root)};
    if (!fs->probe_start) {
        bs_fs_probe_result res = bs_fs_probe_classify(fs, mapped, share_root);
        probe_result(core, &p, &res);
        probe_free(&p);
        return;
    }
    checks->probes = bs_xrealloc(checks->probes, (checks->probe_count + 1) * sizeof *checks->probes);
    checks->probes[checks->probe_count++] = p;
    fs->probe_start(fs->self, mapped, share_root, p.id); /* the answer may come inside it */
}

static void finish_samples(bs_core *core, bs_bg_checks *checks, run *r)
{
    const bs_config *config = bs_core_config(core);
    bs_source_client c = client_of(core, r->kind);
    for (size_t i = 0; i < r->folders.count; i++) {
        const char *sample = r->samples.paths[i];
        if (!sample)
            continue; /* the folder has no files yet: nothing to check */
        size_t rule = 0;
        char *mapped = bs_path_map(config->path_map, config->path_map_count, scope_of(r->kind), sample, &rule);
        char *key = bs_xasprintf("pathmap:%s:file:%s", bs_source_key(r->kind), r->folders.items[i].path);
        if (!mapped) {
            bs_core_notice_raise(core, key, "%s file %s has no path mapping. Run bigscreen paths on this machine.",
                                 c.name, sample);
        } else {
            bs_core_notice_clear(core, key);
            start_probe(core, checks, r, i, mapped, config->path_map[rule].to);
        }
        free(key);
        free(mapped);
    }
    finish(r);
}

/* The sentence for a sample file that can't be read: wayfinder 18's reason
 * table, then the path the Household can look for. Whether the share is
 * up came with the answer (bs_fs_probe_classify, the same ladder as
 * Play's start check), so the share is asked nothing more here. */
static void probe_result(bs_core *core, const probe *p, const bs_fs_probe_result *r)
{
    int err = r->err;
    char *key = bs_xasprintf("sample:%s:%zu", bs_source_key(p->kind), p->folder);
    if (!err) {
        bs_core_notice_clear(core, key);
        free(key);
        return;
    }
    char *mapped = bs_core_shown_path(core, p->mapped);
    BS_LOG_W("check", "%s sample file %s: %s", bs_source_name(p->kind), mapped, bs_fs_strerror(err));
    if (!r->share_up) {
        char *root = p->share_root ? bs_core_shown_path(core, p->share_root) : NULL;
        bs_core_notice_clear(core, key);
        bs_core_notice_raise(core, "media-share", "The Media Share isn't available at %s.", root ? root : "");
        free(root);
    } else if (err == ENOENT || err == ENOTDIR) {
        bs_core_notice_raise(core, key, "This file isn't on the Media Share. Check the path mapping or %s. %s",
                             bs_source_name(p->kind), mapped);
    } else if (err == EACCES || err == EPERM) {
        bs_core_notice_raise(core, key,
                             "bigscreen isn't allowed to read this file. Check its permissions on the NAS. %s",
                             mapped);
    } else {
        bs_core_notice_raise(core, key, "The Media Share couldn't read this file. %s", mapped);
    }
    free(mapped);
    free(key);
}

static void radarr_samples(bs_core *core, bs_bg_checks *checks, run *r)
{
    bs_ptr_list paths = {0};
    bs_catalog_movie_file_paths(bs_core_library_db(core), &paths);
    for (size_t i = 0; i < paths.count; i++)
        if (bs_sample_files_offer(&r->folders, &r->samples, paths.items[i]))
            break;
    bs_ptr_list_clear(&paths, free);
    finish_samples(core, checks, r);
}

/* Sonarr: the next candidate Series whose folder still has no sample. */
static void ask_next_episode_file(bs_core *core, bs_bg_checks *checks, run *r)
{
    while (r->next_candidate < r->candidates.count &&
           r->samples.paths[r->candidates.items[r->next_candidate].folder])
        r->next_candidate++;
    if (r->next_candidate >= r->candidates.count) {
        finish_samples(core, checks, r);
        return;
    }
    char *path = bs_xasprintf("/episodefile?seriesId=%lld", (long long)r->candidates.items[r->next_candidate].series_id);
    ask(core, r, STEP_EPISODES, path);
    free(path);
}

/* ---- Answers ------------------------------------------------------------------- */

static void root_folders(bs_core *core, bs_bg_checks *checks, run *r, const bs_source_client *c)
{
    const bs_config *config = bs_core_config(core);
    char *key = bs_xasprintf("rootfolders:%s", bs_source_key(r->kind));
    if (!r->folders.count) {
        bs_core_notice_raise(core, key,
                             "%s has no root folders, so there is nothing to map. Add one in %s's Settings > Media Management.",
                             c->name, c->name);
        free(key);
        finish(r);
        return;
    }
    bs_core_notice_clear(core, key);
    free(key);
    for (size_t i = 0; i < r->folders.count; i++) {
        const char *folder = r->folders.items[i].path;
        char *to = bs_path_map(config->path_map, config->path_map_count, scope_of(r->kind), folder, NULL);
        char *nkey = bs_xasprintf("pathmap:%s:%s", bs_source_key(r->kind), folder);
        if (!to)
            bs_core_notice_raise(core, nkey, "%s root folder %s has no path mapping. Run bigscreen paths on this machine.",
                                 c->name, folder);
        else
            bs_core_notice_clear(core, nkey);
        free(nkey);
        free(to);
    }
    bs_sample_files_init(&r->samples, r->folders.count);
    if (r->kind == BS_SONARR) {
        ask(core, r, STEP_SERIES, "/series");
    } else if (r->synced) {
        radarr_samples(core, checks, r);
    } else {
        r->step = STEP_WAIT_SYNC;
    }
}

static void on_answer(bs_core *core, bs_bg_checks *checks, run *r, bs_http_response *response)
{
    bs_source_client c = client_of(core, r->kind);
    step was = r->step;
    char *path = was == STEP_EPISODES
                     ? bs_xasprintf("/episodefile?seriesId=%lld",
                                    (long long)r->candidates.items[r->next_candidate].series_id)
                     : bs_xstrdup(was == STEP_SERIES ? "/series" : path_of(r));
    bs_source_reply reply;
    bool ok = bs_source_reply_from_response(&c, path, BS_HTTP_TIMEOUT_MS, response, &reply);
    if (ok) {
        switch (was) {
        case STEP_STATUS: {
            bs_system_status st;
            ok = bs_source_system_status_parse(&c, &st, &reply);
            if (ok && st.app_name && bs_strcasecmp(st.app_name, c.name) != 0) {
                free(reply.message);
                reply.message = bs_xasprintf("%s.url %s points at %s, not %s. Fix %s.url.", c.key, c.config->url,
                                             st.app_name, c.name, c.key);
                reply.error = BS_SOURCE_BAD_REPLY;
                ok = false;
            }
            bs_system_status_clear(&st);
            if (ok)
                ask(core, r, STEP_FOLDERS, bs_path_root_folders);
            break;
        }
        case STEP_FOLDERS:
            ok = bs_source_root_folders_parse(&c, &r->folders, &reply);
            if (ok)
                root_folders(core, checks, r, &c);
            break;
        case STEP_SERIES:
            ok = bs_sample_candidates_from_series(&r->folders, reply.body, reply.body_len, &r->candidates);
            if (!ok)
                bs_source_reply_bad(&c, path, &reply);
            else
                ask_next_episode_file(core, checks, r);
            break;
        case STEP_EPISODES: {
            char *file = NULL;
            ok = bs_episode_files_first_path(reply.body, reply.body_len, &file);
            if (!ok) {
                bs_source_reply_bad(&c, path, &reply);
            } else {
                if (file)
                    bs_sample_files_offer(&r->folders, &r->samples, file);
                free(file);
                r->next_candidate++;
                ask_next_episode_file(core, checks, r);
            }
            break;
        }
        default:
            break;
        }
    }
    if (!ok) {
        /* A source that doesn't answer properly: one Notice, and no more
         * checks of it. */
        bs_core_source_problem(core, r->kind, reply.message ? reply.message : "It didn't answer.");
        finish(r);
    }
    bs_source_reply_clear(&reply);
    free(path);
}

/* ---- Entry points ------------------------------------------------------------------ */

void bs_bg_checks_start(bs_core *core, bs_bg_checks *checks)
{
    if (checks->started)
        return;
    checks->started = true;
    if (!bs_core_config(core))
        return;
    for (int i = 0; i < 2; i++) {
        run *r = &checks->runs[i];
        r->kind = i == 0 ? BS_SONARR : BS_RADARR;
        ask(core, r, STEP_STATUS, bs_path_system_status);
    }
}

bool bs_bg_checks_on_http(bs_core *core, bs_bg_checks *checks, uint64_t id, bs_http_response *response)
{
    if (!id)
        return false;
    for (int i = 0; i < 2; i++) {
        run *r = &checks->runs[i];
        if (r->request == id) {
            r->request = 0;
            on_answer(core, checks, r, response);
            return true;
        }
    }
    return false;
}

bool bs_bg_checks_on_fs(bs_core *core, bs_bg_checks *checks, uint64_t id, const bs_fs_probe_result *result)
{
    for (size_t i = 0; i < checks->probe_count; i++) {
        if (checks->probes[i].id != id)
            continue;
        probe p = checks->probes[i];
        memmove(&checks->probes[i], &checks->probes[i + 1], (checks->probe_count - i - 1) * sizeof *checks->probes);
        checks->probe_count--;
        probe_result(core, &p, result);
        probe_free(&p);
        return true;
    }
    return false;
}

void bs_bg_checks_on_radarr_synced(bs_core *core, bs_bg_checks *checks)
{
    run *r = &checks->runs[1];
    r->synced = true;
    if (r->step == STEP_WAIT_SYNC)
        radarr_samples(core, checks, r);
}
