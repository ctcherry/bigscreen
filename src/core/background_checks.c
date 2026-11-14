#include "core/background_checks.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "core/check_steps.h"
#include "core/core_internal.h"
#include "core/fs_errors.h"
#include "core/log.h"
#include "core/store/catalog.h"
#include "core/timefmt.h"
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

void bs_core_source_partial(bs_core *core, bs_source_kind kind, size_t failed, const char *reason)
{
    char *key = bs_xasprintf("source:%s", bs_source_key(kind));
    if (!bs_core_notice_sentence(core, key)) {
        int64_t last = 0;
        sqlite3 *db = bs_core_library_db(core);
        if (db && bs_catalog_last_sync(db, bs_source_key(kind), &last)) {
            char age[48];
            bs_format_age(bs_core_wall_ms(core) - last, age, sizeof age);
            bs_core_notice_raise(core, key,
                                 "Can't get the Episodes of %zu Series from %s. Showing your library as of %s. %s",
                                 failed, bs_source_name(kind), age, reason);
        } else {
            bs_core_notice_raise(core, key, "Can't get the Episodes of %zu Series from %s. %s", failed,
                                 bs_source_name(kind), reason);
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

typedef struct run {
    bs_source_kind kind;
    bs_check_steps *steps; /* NULL: not started, or nothing to check with */
    uint64_t request;      /* the GET that is out; 0 = none */
    bool wants_paths;      /* the steps asked for the catalog's paths */
    bool synced;           /* this source's catalog is stored */
} run;

typedef struct probe {
    uint64_t id;
    bs_source_kind kind;
    size_t folder;
} probe;

struct bs_bg_checks {
    bool started;
    run runs[2]; /* Sonarr, Radarr */
    probe *probes;
    size_t probe_count;
};

bs_bg_checks *bs_bg_checks_new(void) { return bs_xcalloc(1, sizeof(bs_bg_checks)); }

void bs_bg_checks_free(bs_bg_checks *checks)
{
    if (!checks)
        return;
    for (int i = 0; i < 2; i++)
        bs_check_steps_free(checks->runs[i].steps);
    free(checks->probes);
    free(checks);
}

static run *run_of(bs_bg_checks *checks, bs_source_kind kind) { return &checks->runs[kind == BS_SONARR ? 0 : 1]; }

/* ---- Findings into Notices ------------------------------------------------------ */

static void raise_or_clear(bs_core *core, bool raise, const char *sentence, const char *fmt, ...) BS_PRINTF(4, 5);

static void raise_or_clear(bs_core *core, bool raise, const char *sentence, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *key = bs_xvasprintf(fmt, ap);
    va_end(ap);
    if (raise)
        bs_core_notice_raise(core, key, "%s", sentence);
    else
        bs_core_notice_clear(core, key);
    free(key);
}

/* The only place a finding of the steps becomes a Notice. `ctx` is the core. */
static void on_finding(void *ctx, const bs_check_finding *f)
{
    bs_core *core = ctx;
    const char *key = bs_source_key(f->source);
    bool fail = f->status != BS_CHECK_PASS;
    switch (f->kind) {
    case BS_CHECK_FINDING_SOURCE:
        /* A source that doesn't answer properly: one Notice, and no more
         * checks of it. */
        if (fail)
            bs_core_source_problem(core, f->source, f->notice);
        break;
    case BS_CHECK_FINDING_ROOT_FOLDERS:
        raise_or_clear(core, true, f->notice, "rootfolders:%s", key);
        break;
    case BS_CHECK_FINDING_FOLDER:
        raise_or_clear(core, fail, f->notice, "pathmap:%s:%s", key, f->folder_path);
        break;
    case BS_CHECK_FINDING_SAMPLE_RULE:
        raise_or_clear(core, true, f->notice, "pathmap:%s:file:%s", key, f->folder_path);
        break;
    case BS_CHECK_FINDING_SAMPLE:
        if (!fail) {
            raise_or_clear(core, false, NULL, "pathmap:%s:file:%s", key, f->folder_path);
            raise_or_clear(core, false, NULL, "sample:%s:%zu", key, f->folder);
            break;
        }
        BS_LOG_W("check", "%s sample file %s: %s", bs_source_name(f->source), f->path, bs_fs_strerror(f->err));
        if (f->media_share) {
            raise_or_clear(core, false, NULL, "sample:%s:%zu", key, f->folder);
            bs_core_notice_raise(core, "media-share", "%s", f->notice);
        } else {
            raise_or_clear(core, true, f->notice, "sample:%s:%zu", key, f->folder);
        }
        break;
    }
}

/* ---- Driving the steps ------------------------------------------------------------ */

static void pump(bs_core *core, bs_bg_checks *checks, run *r);

static void answer_probe(bs_core *core, bs_bg_checks *checks, run *r, size_t folder, const bs_fs_probe_result *res)
{
    /* The share's state came with the answer (bs_fs_probe_classify, the
     * same ladder as Play's start check), so it is asked nothing more. */
    bs_check_steps_on_probe(r->steps, folder,
                            &(bs_check_probe_answer){.err = res->err, .share_up = res->share_up, .unc_share_missing = false});
    pump(core, checks, r);
}

/* The sample files from the catalog the source's first good sync stored:
 * Radarr's Movie files, Sonarr's lowest-numbered Episode file of each
 * Series, both in sort-title order. */
static void give_paths(bs_core *core, bs_bg_checks *checks, run *r)
{
    r->wants_paths = false;
    bs_ptr_list paths = {0};
    if (r->kind == BS_RADARR)
        bs_catalog_movie_file_paths(bs_core_library_db(core), &paths);
    else
        bs_catalog_series_sample_paths(bs_core_library_db(core), &paths);
    bs_check_steps_on_catalog_paths(r->steps, (char *const *)paths.items, paths.count);
    bs_ptr_list_clear(&paths, free);
    pump(core, checks, r);
}

/* Starts whatever the steps want next, until they wait for an answer. The
 * fakes answer inside `start` and `probe_start`, which re-enters here; the
 * steps have moved on before they hand a want out, so that is safe. */
static void pump(bs_core *core, bs_bg_checks *checks, run *r)
{
    const bs_ports *ports = bs_core_ports(core);
    for (;;) {
        bs_check_want w = bs_check_steps_next(r->steps);
        switch (w.kind) {
        case BS_CHECK_WANT_HTTP:
            r->request = bs_core_next_request_id(core); /* before start: the answer may come inside it */
            ports->http->start(ports->http->self,
                               &(bs_http_request){.url = w.url, .api_key = w.api_key, .timeout_ms = w.timeout_ms},
                               r->request);
            free(w.url);
            break;
        case BS_CHECK_WANT_PROBE: {
            const bs_fs_port *fs = ports->fs;
            if (!fs->probe_start) {
                bs_fs_probe_result res = bs_fs_probe_classify(fs, w.path, w.share_root);
                answer_probe(core, checks, r, w.folder, &res);
                break;
            }
            probe p = {.id = bs_core_next_request_id(core), .kind = r->kind, .folder = w.folder};
            checks->probes = bs_xrealloc(checks->probes, (checks->probe_count + 1) * sizeof *checks->probes);
            checks->probes[checks->probe_count++] = p;
            fs->probe_start(fs->self, w.path, w.share_root, p.id); /* the answer may come inside it */
            break;
        }
        case BS_CHECK_WANT_CATALOG:
            r->wants_paths = true;
            if (r->synced)
                give_paths(core, checks, r);
            return;
        case BS_CHECK_WANT_NOTHING:
            return;
        }
    }
}

/* ---- Entry points ------------------------------------------------------------------ */

void bs_bg_checks_start(bs_core *core, bs_bg_checks *checks)
{
    if (checks->started)
        return;
    checks->started = true;
    const bs_config *config = bs_core_config(core);
    const bs_http_port *http = bs_core_ports(core)->http;
    if (!config || !http || !http->start)
        return;
    for (int i = 0; i < 2; i++) {
        run *r = &checks->runs[i];
        r->kind = i == 0 ? BS_SONARR : BS_RADARR;
        /* Both sources' sample files come from the catalog. */
        r->steps = bs_check_steps_new(r->kind, config, bs_core_path_style(core), BS_CHECK_SAMPLES_FROM_CATALOG,
                                      on_finding, core);
    }
    for (int i = 0; i < 2; i++)
        pump(core, checks, &checks->runs[i]);
}

bool bs_bg_checks_on_http(bs_core *core, bs_bg_checks *checks, uint64_t id, bs_http_response *response)
{
    if (!id)
        return false;
    for (int i = 0; i < 2; i++) {
        run *r = &checks->runs[i];
        if (r->steps && r->request == id) {
            r->request = 0;
            bs_check_steps_on_http(r->steps, response);
            pump(core, checks, r);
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
        answer_probe(core, checks, run_of(checks, p.kind), p.folder, result);
        return true;
    }
    return false;
}

void bs_bg_checks_on_synced(bs_core *core, bs_bg_checks *checks, bs_source_kind kind)
{
    run *r = run_of(checks, kind);
    r->synced = true;
    if (r->steps && r->wants_paths)
        give_paths(core, checks, r);
}
