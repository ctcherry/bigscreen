#include "core/sync_runner.h"

#include <stdlib.h>

#include "core/artwork.h"
#include "core/catalog_sync.h"
#include "core/log.h"
#include "core/store/catalog.h"
#include "core/tunables.h"
#include "core/util.h"

/* ---- Catalog Sync schedules (ticket 17) -------------------------------------
 *
 * Per source, independently:
 *   - at startup: a full sweep if the last good one (last_full_sweep_<src>
 *     in catalog.db) is older than full_sweep_interval or unknown, else a
 *     light sync;
 *   - quick check: quick_check_interval after the source's last check of
 *     any kind ended; history/since from the newest record the source has
 *     dated (until it has dated one, from when the last good quick check
 *     or full sweep started), less BS_HISTORY_OVERLAP_MS. A light sync
 *     leaves `since` where it was, unless there is none yet. Each good
 *     quick check and full sweep stores `since` (history_since_<src> in
 *     catalog.db), and a start-up light sync takes it back, so the first
 *     quick check after a restart asks for the history from before it
 *     (a rename made while bigscreen was closed). Anything that
 *     may have changed a file escalates to a light sync at once; on Sonarr
 *     the Series history names are marked to be fetched by it. After a
 *     failed light sync or full sweep (or one that left Episodes out, or
 *     an empty reply held; catalog_sync.h) the next scheduled check is a
 *     light sync instead: the schedule is the
 *     retry. A Series whose Episode fetch failed is stored with no
 *     statistics (catalog_sync.h), so that light sync, and every one after
 *     it until one succeeds, fetches it;
 *   - a Sonarr light sync whose stores' commit marks differ (a commit only
 *     half saved, or a deleted state.db; catalog_sync.h) runs as a full
 *     sweep;
 *   - full sweep: full_sweep_interval after the last good one ended; a
 *     failed one is retried at the next scheduled check. One that lost some
 *     Episode fetches is on record as done: the Series it missed are
 *     marked, as above, and survive a restart;
 *   - Refresh catalog: a full sweep of both now (or as soon as the check in
 *     flight ends);
 *   - while a film is starting, in its hold or playing (hold_syncs), no
 *     light sync or full sweep starts: what is due waits for the film to
 *     pause or stop. A quick check still runs; if it finds news, the light
 *     sync it asks for waits, and no further quick check of that source
 *     runs until it has. A sync already running when the film comes on
 *     takes its answers as they come (Sonarr's Episode answers are parsed;
 *     Radarr's /movie reply is kept whole) and commits at the first tick
 *     after the film pauses or stops; the source counts as running until
 *     then. A failed fetch still ends the sync at once.
 * One check at a time per source. */
typedef enum check_kind {
    CHECK_NONE,
    CHECK_QUICK,
    CHECK_LIGHT,
    CHECK_FULL,
} check_kind;

typedef struct source_checks {
    check_kind running;      /* in flight; NONE = idle */
    check_kind next;         /* to start as soon as it's idle; NONE = by the schedule */
    uint64_t request;        /* history/since, /movie or /series in flight; 0 = none */
    int64_t started_wall_ms; /* when the running check started */
    int64_t since_wall_ms;   /* the next quick check asks for history since this; -1 = none yet */
    int64_t history_seen_ms; /* newest history date seen, on the source's clock; -1 = none yet */
    int64_t quick_newest_ms; /* the running quick check's newest history date; -1 = none */
    int64_t quick_due_ms;    /* monotonic; -1 = not until a check has ended */
    int64_t sweep_due_ms;    /* monotonic; -1 = not until a full sweep has ended */
    bool retry_light;        /* the next scheduled check is a light sync */
    bool art_asked;          /* a good sync of this run has asked for the source's art */
    bool commit_waiting;     /* the sync's answers are in; its commit waits for the hold to end */
    /* First launch: Radarr's Movies / Sonarr's Series list are in, or this
     * attempt failed (with its reason). */
    bool first_in;
    bool first_failed;
    char *first_error;
} source_checks;

struct bs_sync_runner {
    sqlite3 *db; /* catalog.db, with state.db attached as "state" */
    const bs_config *config;
    const bs_ports *ports;
    bs_sync_runner_callbacks cb;
    /* The hold the last tick or answer was given: a check that starts
     * outside a tick (an escalation when the check before it ends, Refresh
     * catalog) obeys it too, and a sync whose answers come in under it
     * waits to commit. */
    bool hold_syncs;

    /* Each Catalog Source's checks, by bs_source_kind. Request ids come from
     * the core (request_ids), unique across cores, so a late answer meant
     * for a core closed by Try again can't match a request of the new one. */
    source_checks sources[2];

    /* Sonarr's light sync or full sweep (ticket 08): /series (its request
     * is sources[BS_SONARR].request), then one request per Series whose
     * Episodes are wanted, with the consecutive ids sonarr_episodes_base ..
     * + sonarr_episodes_count - 1. */
    bs_sonarr_sync *sonarr_sync; /* waiting for Episode answers; NULL = none */
    uint64_t sonarr_episodes_base;
    size_t sonarr_episodes_count;
    size_t sonarr_episodes_answered;
    int64_t sonarr_parse_ms; /* core-thread time spent parsing this sync's answers */

    /* Radarr's /movie answer, taken whole while its commit waits
     * (sources[BS_RADARR].commit_waiting); parsed and committed then. */
    bs_http_response radarr_answer;

    /* The art cache was told which handles to keep (once a run, PL-8). */
    bool art_swept;
};

static int64_t monotonic_now(const bs_sync_runner *r) { return r->ports->clock->monotonic_ms(r->ports->clock->self); }
static int64_t wall_now(const bs_sync_runner *r) { return r->ports->clock->wall_ms(r->ports->clock->self); }
static int64_t earliest(int64_t a, int64_t b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

static const bs_source_config *source_config(const bs_sync_runner *r, bs_source_kind kind)
{
    return kind == BS_SONARR ? &r->config->sonarr : &r->config->radarr;
}
static const char *check_name(check_kind kind)
{
    return kind == CHECK_QUICK ? "quick check" : kind == CHECK_FULL ? "full sweep" : "light sync";
}

static void start_due_check(bs_sync_runner *r, bs_source_kind kind);
static void check_ended(bs_sync_runner *r, bs_source_kind kind, bool ok, bool partial);
static void finish_radarr_sync(bs_sync_runner *r, bs_http_response *response);
static void finish_sonarr_sync(bs_sync_runner *r);

/* ---- Lifecycle -------------------------------------------------------------- */

/* The quick check's `since` from the last run (history_since_<src>), or
 * -1. */
static int64_t stored_since(sqlite3 *db, bs_source_kind kind)
{
    char *key = bs_xasprintf("history_since_%s", bs_source_key(kind));
    char *value = bs_catalog_info(db, key);
    free(key);
    int64_t since = -1;
    if (value) {
        char *end;
        long long ms = strtoll(value, &end, 10);
        if (end != value && !*end && ms >= 0)
            since = ms;
    }
    free(value);
    return since;
}

static void store_since(sqlite3 *db, bs_source_kind kind, int64_t since)
{
    char *key = bs_xasprintf("history_since_%s", bs_source_key(kind));
    char *value = bs_xasprintf("%lld", (long long)since);
    if (!bs_catalog_set_info(db, key, value))
        BS_LOG_W("sync", "%s: couldn't store when history was last asked from", bs_source_name(kind));
    free(key);
    free(value);
}

/* Per source, a full sweep if the last good one is older than
 * full_sweep_interval (or there is none), else a light sync, which keeps
 * the last run's `since` (the window is then shorter than
 * full_sweep_interval). They start on the first tick. */
bs_sync_runner *bs_sync_runner_new(sqlite3 *db, const bs_config *config, const bs_ports *ports,
                                   const bs_sync_runner_callbacks *callbacks)
{
    bs_sync_runner *r = bs_xcalloc(1, sizeof *r);
    r->db = db;
    r->config = config;
    r->ports = ports;
    r->cb = *callbacks;
    int64_t wall = wall_now(r), mono = monotonic_now(r);
    for (int k = 0; k < 2; k++) {
        source_checks *s = &r->sources[k];
        *s = (source_checks){
            .since_wall_ms = -1, .history_seen_ms = -1, .quick_newest_ms = -1, .quick_due_ms = -1, .sweep_due_ms = -1};
        int64_t last = 0;
        bool known = bs_catalog_last_full_sweep(db, bs_source_key((bs_source_kind)k), &last);
        int64_t age = known ? wall - last : -1;
        if (!known || age < 0 || age >= config->full_sweep_interval_ms) {
            s->next = CHECK_FULL;
        } else {
            s->next = CHECK_LIGHT;
            s->sweep_due_ms = mono + (config->full_sweep_interval_ms - age);
            s->since_wall_ms = stored_since(db, (bs_source_kind)k);
        }
    }
    return r;
}

void bs_sync_runner_free(bs_sync_runner *r)
{
    if (!r)
        return;
    bs_sync_sonarr_free(r->sonarr_sync); /* a waiting commit's too */
    bs_http_response_clear(&r->radarr_answer);
    for (int k = 0; k < 2; k++)
        free(r->sources[k].first_error);
    free(r);
}

/* ---- Starting and finishing checks ------------------------------------------ */

/* Every check's request goes out the same way; the answer may come back
 * inside start (see ports.h), so the state is set before. */
static void http_start(bs_sync_runner *r, bs_source_kind kind, const char *url, int timeout_ms, uint64_t id)
{
    const bs_http_port *http = r->ports->http;
    http->start(http->self,
                &(bs_http_request){.url = url, .api_key = source_config(r, kind)->api_key, .timeout_ms = timeout_ms},
                id);
}

static void start_check(bs_sync_runner *r, bs_source_kind kind, check_kind check)
{
    source_checks *s = &r->sources[kind];
    /* A light sync fetches only some Series, so it can't heal a commit that
     * reached one store and not the other (ADR 0009): a sweep does. */
    if (kind == BS_SONARR && check == CHECK_LIGHT && !bs_sync_stores_agree(r->db, bs_source_key(kind))) {
        BS_LOG_I("sync", "the last Sonarr sync was only half saved; fetching every Series");
        check = CHECK_FULL;
    }
    const bs_http_port *http = r->ports->http;
    if (!http || !http->start) {
        BS_LOG_W("sync", "%s %s failed; keeping the last good catalog: there is no network access", bs_source_name(kind),
                 check_name(check));
        s->running = check; /* so the check ends, and the schedule moves on */
        s->started_wall_ms = wall_now(r); /* or the wall clock says it is due again at once (due_check) */
        check_ended(r, kind, false, false);
        return;
    }
    char *url;
    int timeout = BS_HTTP_CATALOG_TIMEOUT_MS;
    if (check == CHECK_QUICK) {
        url = bs_sync_history_url(kind, source_config(r, kind), s->since_wall_ms);
        timeout = BS_HTTP_TIMEOUT_MS;
    } else if (kind == BS_RADARR) {
        url = bs_sync_radarr_light_url(&r->config->radarr); /* a full sweep is the same one call */
    } else {
        url = bs_sync_sonarr_series_url(&r->config->sonarr);
        r->sonarr_parse_ms = 0;
    }
    BS_LOG_D("sync", "%s: %s", bs_source_name(kind), check_name(check));
    s->running = check;
    s->started_wall_ms = wall_now(r);
    s->request = r->cb.request_ids(r->cb.ctx, 1);
    http_start(r, kind, url, timeout, s->request);
    free(url);
}

/* A check ended (well or not): the schedule moves on from now. */
static void check_ended(bs_sync_runner *r, bs_source_kind kind, bool ok, bool partial)
{
    source_checks *s = &r->sources[kind];
    check_kind ran = s->running;
    int64_t now = monotonic_now(r);
    s->running = CHECK_NONE;
    s->request = 0;
    s->quick_due_ms = now + r->config->quick_check_interval_ms;
    int64_t newest = s->quick_newest_ms;
    s->quick_newest_ms = -1;
    if (ok) {
        if (newest >= 0) {
            /* The source's clock, not this machine's: the newest record it
             * has dated, less the overlap. */
            s->since_wall_ms = newest - BS_HISTORY_OVERLAP_MS;
            if (newest > s->history_seen_ms)
                s->history_seen_ms = newest;
        } else if (s->history_seen_ms < 0 && (ran != CHECK_LIGHT || s->since_wall_ms < 0)) {
            /* Until the source has dated something, this machine's clock.
             * Not after a light sync, unless there is no `since` yet: one
             * that replaced a quick check (the retry after a failure) would
             * skip the history between the last good check and itself. */
            int64_t since = s->started_wall_ms - BS_HISTORY_OVERLAP_MS;
            if (since > s->since_wall_ms)
                s->since_wall_ms = since;
        }
        /* A light sync never moves it, so only these store it. */
        if (ran != CHECK_LIGHT && s->since_wall_ms >= 0)
            store_since(r->db, kind, s->since_wall_ms);
        if (ran != CHECK_QUICK)
            s->retry_light = partial;
        if (ran == CHECK_FULL) {
            s->sweep_due_ms = now + r->config->full_sweep_interval_ms;
            bs_catalog_record_full_sweep(r->db, bs_source_key(kind), wall_now(r));
        }
    } else {
        if (ran != CHECK_QUICK)
            s->retry_light = true;
        if (ran == CHECK_FULL)
            s->sweep_due_ms = s->quick_due_ms; /* retried at the next check */
    }
    r->cb.schedule_changed(r->cb.ctx); /* the deadline moved */
    /* An escalation or a Refresh catalog that waited for this one. */
    if (s->next)
        start_due_check(r, kind);
}

/* What is due on an idle source now (section "schedules" above):
 * a waiting escalation, Refresh catalog or first-launch retry; else a due
 * full sweep; else, at the quick check's time, a light sync when one is
 * owed (a retry, or no `since` yet) and a quick check otherwise. The one
 * rule both tick and next_deadline_ms follow: if they disagreed, the
 * deadline would say "now", the tick start nothing, and the loop spin. */
static check_kind due_check(const bs_sync_runner *r, const source_checks *s, int64_t now)
{
    if (s->next)
        return s->next;
    if (s->sweep_due_ms >= 0 && now >= s->sweep_due_ms)
        return CHECK_FULL;
    /* The monotonic clock stops while the machine is suspended: the wall
     * clock says when a whole interval has gone by since the last check. */
    if (s->quick_due_ms >= 0 &&
        (now >= s->quick_due_ms || wall_now(r) - s->started_wall_ms >= r->config->quick_check_interval_ms))
        return s->retry_light || s->since_wall_ms < 0 ? CHECK_LIGHT : CHECK_QUICK;
    return CHECK_NONE;
}

/* A film is on (`hold_syncs`): a light sync or full sweep waits, and what
 * is due stays due. A quick check still runs. */
static bool held(check_kind check, bool hold_syncs) { return hold_syncs && check != CHECK_QUICK; }

/* Starts whatever is due on `kind` now, if it is idle and not held. */
static void start_due_check(bs_sync_runner *r, bs_source_kind kind)
{
    source_checks *s = &r->sources[kind];
    if (s->running)
        return;
    check_kind check = due_check(r, s, monotonic_now(r));
    if (!check || held(check, r->hold_syncs))
        return;
    s->next = CHECK_NONE;
    start_check(r, kind, check);
}

/* A sync whose answers came in while a film was on commits once the hold
 * is off. */
static void commit_if_waiting(bs_sync_runner *r, bs_source_kind kind)
{
    source_checks *s = &r->sources[kind];
    if (!s->commit_waiting || r->hold_syncs)
        return;
    s->commit_waiting = false;
    BS_LOG_D("sync", "%s %s: the film is paused or stopped; committing", bs_source_name(kind), check_name(s->running));
    if (kind == BS_RADARR) {
        bs_http_response answer = r->radarr_answer;
        r->radarr_answer = (bs_http_response){0};
        finish_radarr_sync(r, &answer);
        bs_http_response_clear(&answer);
    } else {
        finish_sonarr_sync(r);
    }
}

void bs_sync_runner_tick(bs_sync_runner *r, bool hold_syncs)
{
    r->hold_syncs = hold_syncs;
    for (int k = 0; k < 2; k++) {
        commit_if_waiting(r, (bs_source_kind)k);
        start_due_check(r, (bs_source_kind)k);
    }
}

/* When a check is next due on either source (now, for one that may start
 * now, or a waiting commit once the hold is off). A source whose due check
 * or commit is held counts for nothing: it waits for the hold to end, which
 * the core's next deadline after that sees. */
int64_t bs_sync_runner_next_deadline_ms(const bs_sync_runner *r, bool hold_syncs)
{
    int64_t now = monotonic_now(r), next = -1;
    for (int k = 0; k < 2; k++) {
        const source_checks *s = &r->sources[k];
        if (s->running) {
            if (s->commit_waiting && !hold_syncs)
                return now;
            continue;
        }
        check_kind check = due_check(r, s, now);
        if (check && held(check, hold_syncs))
            continue;
        if (check)
            return now;
        next = earliest(next, earliest(s->quick_due_ms, s->sweep_due_ms));
    }
    return next;
}

void bs_sync_runner_refresh(bs_sync_runner *r)
{
    for (int k = 0; k < 2; k++) {
        source_checks *s = &r->sources[k];
        if (s->running == CHECK_FULL)
            continue;
        s->next = CHECK_FULL;
        start_due_check(r, (bs_source_kind)k);
    }
}

/* ---- The quick check ---------------------------------------------------------- */

static void finish_quick_check(bs_sync_runner *r, bs_source_kind kind, bs_http_response *response)
{
    size_t found = 0;
    char *error = NULL;
    int64_t newest = -1;
    bs_id_list named = {0};
    if (bs_sync_history_apply(kind, source_config(r, kind), response, r->sources[kind].history_seen_ms, &found,
                              &newest, kind == BS_SONARR ? &named : NULL, &error)) {
        r->sources[kind].quick_newest_ms = newest;
        BS_LOG_D("sync", "%s quick check: %zu change%s", bs_source_name(kind), found, found == 1 ? "" : "s");
        /* The Series history names are fetched by the light sync whatever
         * their statistics (a renamed file moves none of them). Marked in
         * catalog.db, so a light sync that fails, or waits past a restart,
         * still fetches them. */
        char *mark_error = NULL;
        bool marked = true;
        if (named.count && !bs_catalog_want_series(r->db, named.items, named.count, &mark_error)) {
            /* A light sync could skip the Series for good: a sweep fetches
             * every one (Codex R2D2). That is only in memory, and a film
             * holds it back, so the check also ends as failed for the
             * history cursor: `since` isn't stored past these records, and
             * the next check (after a restart too) sees them again and
             * retries the mark (Codex R3C-3). */
            BS_LOG_W("sync", "Sonarr: couldn't mark the Series history named, so a full sweep is next: %s",
                     mark_error);
            r->sources[kind].next = CHECK_FULL;
            marked = false;
        }
        free(mark_error);
        if (found && !r->sources[kind].next)
            r->sources[kind].next = CHECK_LIGHT; /* escalates at once */
        r->cb.source_recovered(r->cb.ctx, kind);
        check_ended(r, kind, marked, false);
    } else {
        r->cb.source_problem(r->cb.ctx, kind, error);
        check_ended(r, kind, false, false);
    }
    bs_id_list_clear(&named);
    free(error);
}

/* ---- Radarr: the light sync and the full sweep (one /movie call) ------------- */

/* Asks for the source's art after a good sync: only when it changed
 * something, or at the first good sync of the run (asking again is what
 * repairs art whose download failed in an earlier run). What the sync
 * removed is forgotten; `before` is NULL when nothing was committed (an
 * unchanged Radarr reply), and then nothing is. */
static void ask_for_art(bs_sync_runner *r, bs_source_kind kind, const bs_ptr_list *before, size_t changed)
{
    source_checks *s = &r->sources[kind];
    if (!changed && s->art_asked)
        return;
    s->art_asked = true;
    if (before) {
        bs_ptr_list after;
        bs_artwork_catalog_handles(r->db, &after);
        bs_artwork_forget_gone(before, &after, r->ports->artwork);
        bs_ptr_list_clear(&after, free);
    }
    if (kind == BS_RADARR)
        bs_artwork_request_library(r->db, &r->config->radarr, r->ports->artwork);
    else
        bs_artwork_request_series(r->db, &r->config->sonarr, r->ports->artwork);
    /* Both sources' first good sync is in: what the catalog doesn't name
     * is swept from the art cache, once (PL-8). Until then one source
     * failed or held an empty reply, and its Titles' art must stay. */
    if (!r->art_swept && r->sources[BS_RADARR].art_asked && r->sources[BS_SONARR].art_asked) {
        r->art_swept = true;
        bs_artwork_keep_catalog(r->db, r->ports->artwork);
    }
}

/* The sync's answer is parsed and committed here on the core's thread,
 * then the art is asked for. A light sync whose reply both stores already
 * hold (catalog_sync.h) skips the parse and the commit. */
/* Radarr sent a reply to parse (not a failed fetch or an error status). */
static bool radarr_answered(const bs_http_response *response)
{
    return response->outcome == BS_HTTP_OK && response->status >= 200 && response->status < 300;
}

static void finish_radarr_sync(bs_sync_runner *r, bs_http_response *response)
{
    source_checks *s = &r->sources[BS_RADARR];
    int64_t started = monotonic_now(r);
    /* The mark comes before the parse, which takes the body. */
    bool answered = radarr_answered(response);
    char *mark = answered ? bs_sync_body_mark(response->body, response->body_len) : NULL;
    size_t body_len = response->body_len;
    bool unchanged = s->running == CHECK_LIGHT && mark && bs_sync_radarr_unchanged(r->db, mark);
    bs_sync_result result = {0};
    bs_ptr_list before = {0};
    if (unchanged) {
        result.ok = true;
    } else {
        bs_movie_list movies;
        if (bs_sync_radarr_parse(&r->config->radarr, response, &movies, &result.error)) {
            bs_artwork_catalog_handles(r->db, &before);
            bs_sync_radarr_commit(r->db, &movies, wall_now(r), mark, &result);
        }
        bs_movie_list_clear(&movies);
    }
    if (result.ok) {
        int64_t committed = monotonic_now(r);
        ask_for_art(r, BS_RADARR, unchanged ? NULL : &before, result.changed.count);
        /* The age "Showing your library as of ..." counts from here. This
         * is the one write to catalog.db outside a sync's transaction. */
        bs_catalog_record_sync(r->db, "radarr", wall_now(r));
        s->first_in = true;
        int64_t notified = monotonic_now(r);
        /* Nothing changed: the screens aren't reloaded. A repaired half
         * commit may have written Arrivals only (Codex R2D3). */
        if (result.changed.count || result.repaired)
            r->cb.data_changed(r->cb.ctx);
        if (unchanged)
            BS_LOG_I("sync", "Radarr %s: the reply is the one stored (%zu bytes); not parsed again in %lld ms",
                     check_name(s->running), body_len, (long long)(committed - started));
        else
            BS_LOG_I("sync", "Radarr %s: %zu Movies, %zu changed; parsed and committed in %lld ms, screens %lld ms",
                     check_name(s->running), result.title_count, result.changed.count,
                     (long long)(committed - started), (long long)(monotonic_now(r) - notified));
        r->cb.source_recovered(r->cb.ctx, BS_RADARR);
        r->cb.source_synced(r->cb.ctx, BS_RADARR);
    } else if (result.held_empty) {
        r->cb.source_empty(r->cb.ctx, BS_RADARR);
    } else {
        const char *reason = result.error ? result.error : "Its Movies couldn't be fetched.";
        r->cb.source_problem(r->cb.ctx, BS_RADARR, reason);
        s->first_failed = true;
        free(s->first_error);
        s->first_error = bs_xstrdup(reason);
    }
    bs_ptr_list_clear(&before, free);
    free(mark);
    bool ok = result.ok;
    bs_sync_result_clear(&result);
    check_ended(r, BS_RADARR, ok, false);
    r->cb.first_step(r->cb.ctx);
}

/* ---- Sonarr: the light sync and the full sweep -------------------------------- */

static void sonarr_answers_in(bs_sync_runner *r);

/* /series, then the Episode requests, and the last Episode answer commits
 * the lot (catalog_sync.h has the steps). */
static void finish_sonarr_sync(bs_sync_runner *r)
{
    source_checks *s = &r->sources[BS_SONARR];
    bs_sonarr_sync *sync = r->sonarr_sync;
    r->sonarr_sync = NULL;
    r->sonarr_episodes_count = 0;
    int64_t started = monotonic_now(r);
    bs_ptr_list before;
    bs_artwork_catalog_handles(r->db, &before);
    bs_sync_result result;
    bs_sync_sonarr_commit(sync, r->db, wall_now(r), &result);
    if (result.ok) {
        int64_t committed = monotonic_now(r);
        ask_for_art(r, BS_SONARR, &before, result.changed.count);
        /* As for Radarr: the age counts from here, and a good sync clears
         * the unreachable Notice. Not when some Series' Episodes couldn't
         * be fetched (code review KD-05): those are as old as the last
         * whole sync, so the age stays, and the Notice says so instead. */
        bool whole = result.episodes_failed == 0;
        if (whole)
            bs_catalog_record_sync(r->db, "sonarr", wall_now(r));
        int64_t notified = monotonic_now(r);
        if (result.changed.count || result.repaired || result.watch_moved)
            r->cb.data_changed(r->cb.ctx);
        BS_LOG_I("sync",
                 "Sonarr %s: %zu Series, Episodes fetched for %zu (%zu failed), %zu Episodes; %zu changed;"
                 " parsed in %lld ms, committed in %lld ms, screens %lld ms",
                 check_name(s->running), result.title_count, result.episodes_fetched, result.episodes_failed,
                 result.episode_count, result.changed.count, (long long)r->sonarr_parse_ms,
                 (long long)(committed - started), (long long)(monotonic_now(r) - notified));
        if (whole)
            r->cb.source_recovered(r->cb.ctx, BS_SONARR);
        else
            r->cb.source_partial(r->cb.ctx, BS_SONARR, result.episodes_failed, result.episodes_error);
        r->cb.source_synced(r->cb.ctx, BS_SONARR);
    } else {
        const char *reason = result.error ? result.error : "Its Series couldn't be saved.";
        r->cb.source_problem(r->cb.ctx, BS_SONARR, reason);
        s->first_in = false;
        s->first_failed = true;
        free(s->first_error);
        s->first_error = bs_xstrdup(reason);
    }
    bs_ptr_list_clear(&before, free);
    bool ok = result.ok;
    /* Series whose Episodes couldn't be fetched were stored with no
     * statistics: the next scheduled check is a light sync, which asks for
     * them again (after a sweep too), not left until something else
     * changes. */
    bool partial = result.episodes_failed > 0;
    bs_sync_result_clear(&result);
    bs_sync_sonarr_free(sync);
    check_ended(r, BS_SONARR, ok, partial);
    r->cb.first_step(r->cb.ctx);
}

static void on_sonarr_series(bs_sync_runner *r, bs_http_response *response)
{
    source_checks *s = &r->sources[BS_SONARR];
    int64_t started = monotonic_now(r);
    char *error = NULL;
    bool held_empty = false;
    bs_sonarr_sync *sync = bs_sync_sonarr_series_apply(r->db, &r->config->sonarr, response, s->running == CHECK_FULL,
                                                       &held_empty, &error);
    r->sonarr_parse_ms += monotonic_now(r) - started;
    if (!sync) {
        if (held_empty) {
            r->cb.source_empty(r->cb.ctx, BS_SONARR);
        } else {
            const char *reason = error ? error : "Its Series couldn't be fetched.";
            r->cb.source_problem(r->cb.ctx, BS_SONARR, reason);
            s->first_failed = true;
            free(s->first_error);
            s->first_error = bs_xstrdup(reason);
        }
        free(error);
        check_ended(r, BS_SONARR, false, false);
        r->cb.first_step(r->cb.ctx);
        return;
    }
    size_t wanted = bs_sync_sonarr_wanted(sync);
    /* Set everything up before the first start: answers may come back
     * inside it, and the last one finishes (and frees) the sync. */
    bs_ptr_list urls = {0};
    for (size_t i = 0; i < wanted; i++)
        bs_ptr_list_push(&urls, bs_sync_sonarr_episodes_url(sync, i));
    r->sonarr_sync = sync;
    r->sonarr_episodes_base = r->cb.request_ids(r->cb.ctx, wanted);
    r->sonarr_episodes_count = wanted;
    r->sonarr_episodes_answered = 0;
    uint64_t base = r->sonarr_episodes_base;
    /* The Series list is in: on a first launch Home can appear while the
     * Episodes fill in. */
    s->first_in = true;
    if (!wanted) {
        sonarr_answers_in(r);
    } else {
        r->cb.first_step(r->cb.ctx);
        for (size_t i = 0; i < wanted; i++)
            http_start(r, BS_SONARR, urls.items[i], BS_HTTP_CATALOG_TIMEOUT_MS, base + i);
    }
    bs_ptr_list_clear(&urls, free);
}

/* Whether `id` is one of the current Sonarr sync's Episode requests. */
static bool is_sonarr_episodes(const bs_sync_runner *r, uint64_t id)
{
    return r->sonarr_sync && id >= r->sonarr_episodes_base && id < r->sonarr_episodes_base + r->sonarr_episodes_count;
}

static void on_sonarr_episodes(bs_sync_runner *r, uint64_t id, bs_http_response *response)
{
    int64_t started = monotonic_now(r);
    bs_sync_sonarr_episodes_apply(r->sonarr_sync, (size_t)(id - r->sonarr_episodes_base), response);
    r->sonarr_parse_ms += monotonic_now(r) - started;
    if (++r->sonarr_episodes_answered == r->sonarr_episodes_count)
        sonarr_answers_in(r);
}

/* Every answer of the Sonarr sync is in: it commits now, or, while a film
 * is on, at the first tick after it pauses or stops (commit_if_waiting). */
static void sonarr_answers_in(bs_sync_runner *r)
{
    source_checks *s = &r->sources[BS_SONARR];
    if (r->hold_syncs) {
        s->commit_waiting = true;
        BS_LOG_D("sync", "Sonarr %s: answers in; the commit waits for the film", check_name(s->running));
        return;
    }
    finish_sonarr_sync(r);
}

bool bs_sync_runner_on_http(bs_sync_runner *r, uint64_t id, bs_http_response *response, bool hold_syncs)
{
    if (!id)
        return false;
    r->hold_syncs = hold_syncs;
    for (int k = 0; k < 2; k++) {
        source_checks *s = &r->sources[k];
        if (id != s->request)
            continue;
        s->request = 0;
        if (s->running == CHECK_QUICK) {
            finish_quick_check(r, (bs_source_kind)k, response);
        } else if (k == BS_RADARR && hold_syncs && radarr_answered(response)) {
            /* A film came on while it ran: the answer is kept whole, and
             * parsed and committed when the film pauses or stops. A failed
             * fetch has nothing to parse or commit: it ends now, as
             * Sonarr's failed /series does. */
            r->radarr_answer = *response;
            *response = (bs_http_response){0};
            s->commit_waiting = true;
            BS_LOG_D("sync", "Radarr %s: answer in; the commit waits for the film", check_name(s->running));
        } else if (k == BS_RADARR) {
            finish_radarr_sync(r, response);
        } else {
            on_sonarr_series(r, response);
        }
        return true;
    }
    if (is_sonarr_episodes(r, id)) {
        on_sonarr_episodes(r, id, response);
        return true;
    }
    return false;
}

/* ---- First launch ---------------------------------------------------------------- */

bs_sync_source_status bs_sync_runner_status(const bs_sync_runner *r, bs_source_kind kind)
{
    const source_checks *s = &r->sources[kind];
    return (bs_sync_source_status){.running = s->running != CHECK_NONE,
                                   .first_in = s->first_in,
                                   .first_failed = s->first_failed,
                                   .first_error = s->first_error};
}

/* A light sync of each source that hasn't answered (they're idle: both
 * failed). */
void bs_sync_runner_retry_first(bs_sync_runner *r)
{
    for (int k = 0; k < 2; k++) {
        source_checks *s = &r->sources[k];
        if (s->first_in || s->running)
            continue;
        s->first_failed = false;
        if (!s->next)
            s->next = CHECK_LIGHT;
        start_due_check(r, (bs_source_kind)k);
    }
}
