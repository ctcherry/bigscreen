#include "core/home_rules.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/store/db.h"
#include "core/tunables.h"
#include "core/util.h"

#define DAY_MS (24LL * 60 * 60 * 1000)

const char *bs_home_row_title(bs_home_row_kind row)
{
    switch (row) {
    case BS_HOME_CONTINUE:
        return "Continue Watching";
    case BS_HOME_NEXT_UP:
        return "Next Up";
    case BS_HOME_RECENT_EPISODES:
        return "Recently Added Episodes";
    case BS_HOME_RECENT_MOVIES:
        return "Recently Added Movies";
    default:
        return "";
    }
}

bool bs_home_unplayable(sqlite3 *db, bs_subject_kind kind, const char *key)
{
    return bs_library_unplayable(db, kind, key, NULL); /* ticket 21 */
}

/* ---- The rules ---------------------------------------------------------------- */

typedef struct pick_list {
    bs_home_pick *items;
    size_t count;
} pick_list;

/* Newest first; ties keep the input order (A–Z, then episode order). */
static int newest_first(const void *pa, const void *pb)
{
    const bs_home_pick *a = pa, *b = pb;
    if (a->order_ms != b->order_ms)
        return a->order_ms > b->order_ms ? -1 : 1;
    if (a->kind != b->kind)
        return a->kind < b->kind ? -1 : 1;
    if (a->source != b->source)
        return a->source < b->source ? -1 : 1;
    return a->episode < b->episode ? -1 : a->episode > b->episode;
}

static void finish_row(pick_list *list, bs_home_picks *out, bs_home_row_kind row)
{
    qsort(list->items, list->count, sizeof *list->items, newest_first);
    size_t n = list->count < BS_HOME_ROW_CAP ? list->count : BS_HOME_ROW_CAP;
    memcpy(out->items[row], list->items, n * sizeof *list->items);
    out->count[row] = n;
    list->count = 0;
}

static bool within(int64_t now_ms, int64_t when_ms, int days) { return now_ms - when_ms <= (int64_t)days * DAY_MS; }

/* Keeps `at_ms` as the picks' next change when it is the earliest after now. */
static void note_change(bs_home_picks *out, int64_t now_ms, int64_t at_ms)
{
    if (at_ms > now_ms && (out->next_change_ms < 0 || at_ms < out->next_change_ms))
        out->next_change_ms = at_ms;
}

/* within(), noting when it turns false: the first millisecond past the window. */
static bool within_noted(bs_home_picks *out, int64_t now_ms, int64_t when_ms, int days)
{
    if (!within(now_ms, when_ms, days))
        return false;
    note_change(out, now_ms, when_ms + (int64_t)days * DAY_MS + 1);
    return true;
}

/* A Series' Continue Watching Episode, or -1: its most recently played
 * playable Episode with a Resume Point, unless a later regular Episode
 * became Watched after that Resume Point was set. */
static int continue_episode(const bs_home_series_input *s)
{
    int best = -1;
    for (size_t e = 0; e < s->count; e++) {
        const bs_library_episode *ep = &s->episodes[e];
        if (ep->status != BS_EPISODE_PLAYABLE || ep->watch.resume_ms <= 0 || ep->watch.watched || s->unplayable[e])
            continue;
        /* Ties keep the first: a multi-episode file shows as its first Episode. */
        if (best < 0 || s->times[e].last_played_ms > s->times[best].last_played_ms)
            best = (int)e;
    }
    if (best < 0)
        return -1;
    for (size_t e = (size_t)best + 1; e < s->count; e++)
        if (s->episodes[e].season > 0 && s->episodes[e].watch.watched &&
            s->times[e].watched_at_ms > s->times[best].last_played_ms)
            return -1;
    return best;
}

/* Recently added Episodes come in Season order, specials after the
 * regular Seasons. */
static bool earlier_episode(const bs_library_episode *a, const bs_library_episode *b)
{
    int sa = a->season > 0 ? a->season : INT_MAX, sb = b->season > 0 ? b->season : INT_MAX;
    return sa != sb ? sa < sb : a->number < b->number;
}

/* Inside the Recently Added window. Its end is noted only for the picks a
 * row keeps (note_leaving): a Title beyond BS_HOME_ROW_CAP changes nothing
 * shown when it leaves (Codex R2S2), and an older one can't move into a
 * newest-first row through time passing alone. */
static bool recently_arrived(const bs_home_times *t, int64_t now_ms)
{
    return t->arrival_ms >= 0 && within(now_ms, t->arrival_ms, BS_RECENTLY_ADDED_WINDOW_DAYS);
}

static void note_leaving(bs_home_picks *out, int64_t now_ms, int64_t arrival_ms)
{
    note_change(out, now_ms, arrival_ms + (int64_t)BS_RECENTLY_ADDED_WINDOW_DAYS * DAY_MS + 1);
}

/* An Episode a Recently Added Episodes card counts, on the card or in "+N more". */
static bool fresh_episode(const bs_home_series_input *si, size_t e, int64_t now_ms)
{
    const bs_library_episode *ep = &si->episodes[e];
    return ep->status == BS_EPISODE_PLAYABLE && !ep->watch.watched && !si->unplayable[e] &&
           recently_arrived(&si->times[e], now_ms);
}

void bs_home_decide(const bs_home_input *in, int64_t now_ms, bs_home_picks *out)
{
    memset(out, 0, sizeof *out);
    out->next_change_ms = -1;
    size_t most = in->movie_count + in->series_count;
    pick_list list = {bs_xcalloc(most ? most : 1, sizeof *list.items), 0};
    bool *movie_continues = bs_xcalloc(in->movie_count + 1, sizeof *movie_continues);
    /* Per Series: the highest row it qualifies for (dedup). */
    bool *series_taken = bs_xcalloc(in->series_count + 1, sizeof *series_taken);

    /* Continue Watching. */
    for (size_t i = 0; i < in->movie_count; i++) {
        const bs_home_movie_input *m = &in->movies[i];
        if (m->watch.watched || m->watch.resume_ms <= 0 || m->unplayable)
            continue;
        movie_continues[i] = true;
        list.items[list.count++] = (bs_home_pick){BS_SUBJECT_MOVIE, i, 0, 0, m->times.last_played_ms, false};
    }
    for (size_t s = 0; s < in->series_count; s++) {
        int e = continue_episode(&in->series[s]);
        if (e < 0)
            continue;
        series_taken[s] = true;
        list.items[list.count++] =
            (bs_home_pick){BS_SUBJECT_EPISODE, s, (size_t)e, 0, in->series[s].times[e].last_played_ms, false};
    }
    finish_row(&list, out, BS_HOME_CONTINUE);

    /* Next Up. */
    bool *series_next_up = bs_xcalloc(in->series_count + 1, sizeof *series_next_up);
    for (size_t s = 0; s < in->series_count; s++) {
        const bs_home_series_input *si = &in->series[s];
        if (series_taken[s] || si->follow == BS_FOLLOW_IGNORED)
            continue;
        int e = bs_next_up_index(si->episodes, si->count);
        if (e < 0)
            continue;
        const bs_library_episode *next = &si->episodes[e];
        /* No file: a Missing card once it aired longer ago than the grace
         * period; before that (or with no air date) the Series is left out. */
        bool missing = next->status != BS_EPISODE_PLAYABLE;
        if (missing && !(next->status == BS_EPISODE_MISSING && next->air_ms >= 0 &&
                         now_ms - next->air_ms > in->missing_grace_ms)) {
            if (next->air_ms >= 0) /* the card appears once the grace period is over */
                note_change(out, now_ms, next->air_ms + in->missing_grace_ms + 1);
            continue;
        }
        int64_t activity = si->last_activity_ms, arrival = si->times[e].arrival_ms;
        bool qualifies = si->follow == BS_FOLLOW_FOLLOWING ||
                         (activity > 0 && within_noted(out, now_ms, activity, BS_NEXT_UP_WINDOW_DAYS)) ||
                         (activity > 0 && arrival > activity);
        if (!qualifies)
            continue;
        series_next_up[s] = true;
        list.items[list.count++] =
            (bs_home_pick){BS_SUBJECT_EPISODE, s, (size_t)e, 0, arrival > activity ? arrival : activity, missing};
    }
    for (size_t s = 0; s < in->series_count; s++)
        series_taken[s] = series_taken[s] || series_next_up[s];
    finish_row(&list, out, BS_HOME_NEXT_UP);
    free(series_next_up);

    /* Recently Added Episodes: one card per Series. */
    for (size_t s = 0; s < in->series_count; s++) {
        const bs_home_series_input *si = &in->series[s];
        if (series_taken[s] || si->follow == BS_FOLLOW_IGNORED)
            continue;
        int first = -1, fresh = 0;
        int64_t newest = -1;
        for (size_t e = 0; e < si->count; e++) {
            const bs_library_episode *ep = &si->episodes[e];
            if (!fresh_episode(si, e, now_ms))
                continue;
            fresh++;
            if (first < 0 || earlier_episode(ep, &si->episodes[first]))
                first = (int)e;
            if (si->times[e].arrival_ms > newest)
                newest = si->times[e].arrival_ms;
        }
        if (first < 0)
            continue;
        /* "+N more" counts the new Episodes beyond the card's file. */
        int on_card = 0;
        for (size_t e = 0; e < si->count; e++)
            if (si->episodes[e].file_id == si->episodes[first].file_id && fresh_episode(si, e, now_ms))
                on_card++;
        list.items[list.count++] = (bs_home_pick){BS_SUBJECT_EPISODE, s, (size_t)first, fresh - on_card, newest, false};
    }
    finish_row(&list, out, BS_HOME_RECENT_EPISODES);
    /* Each counted Episode leaving changes its card (the count, the card's
     * file, or the card itself). */
    for (size_t i = 0; i < out->count[BS_HOME_RECENT_EPISODES]; i++) {
        const bs_home_series_input *si = &in->series[out->items[BS_HOME_RECENT_EPISODES][i].source];
        for (size_t e = 0; e < si->count; e++)
            if (fresh_episode(si, e, now_ms))
                note_leaving(out, now_ms, si->times[e].arrival_ms);
    }

    /* Recently Added Movies. */
    for (size_t i = 0; i < in->movie_count; i++) {
        const bs_home_movie_input *m = &in->movies[i];
        if (movie_continues[i] || m->watch.watched || m->unplayable || !recently_arrived(&m->times, now_ms))
            continue;
        list.items[list.count++] = (bs_home_pick){BS_SUBJECT_MOVIE, i, 0, 0, m->times.arrival_ms, false};
    }
    finish_row(&list, out, BS_HOME_RECENT_MOVIES);
    for (size_t i = 0; i < out->count[BS_HOME_RECENT_MOVIES]; i++)
        note_leaving(out, now_ms, out->items[BS_HOME_RECENT_MOVIES][i].order_ms);

    free(series_taken);
    free(movie_continues);
    free(list.items);
}

/* ---- From the stores ---------------------------------------------------------- */

static char *episode_overview(sqlite3 *db, const char *key)
{
    sqlite3_stmt *st;
    char *out = NULL;
    if (sqlite3_prepare_v2(db, "SELECT overview FROM episode WHERE key = ?1", -1, &st, NULL) != SQLITE_OK)
        return NULL;
    bs_db_bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW)
        out = bs_db_column_dup(st, 0);
    sqlite3_finalize(st);
    if (out && !*out) {
        free(out);
        out = NULL;
    }
    return out;
}

static void set_images(bs_home_card *c, const char *poster, const char *fanart, const char *clearlogo)
{
    c->images[BS_IMAGE_POSTER] = poster ? bs_xstrdup(poster) : NULL;
    c->images[BS_IMAGE_FANART] = fanart ? bs_xstrdup(fanart) : NULL;
    c->images[BS_IMAGE_CLEARLOGO] = clearlogo ? bs_xstrdup(clearlogo) : NULL;
}

static bool movie_card(sqlite3 *db, const char *key, bs_home_card *c)
{
    bs_library_movie m;
    bs_library_movie_details d;
    if (!bs_library_movie_get(db, key, &m, &d))
        return false;
    *c = (bs_home_card){
        .kind = BS_SUBJECT_MOVIE,
        .key = bs_xstrdup(m.key),
        .title = bs_xstrdup(m.title),
        .year = m.year,
        .runtime_min = m.runtime_min,
        .rating = d.rating,
        .certification = d.certification ? bs_xstrdup(d.certification) : NULL,
        .overview = d.overview ? bs_xstrdup(d.overview) : NULL,
        .progress = bs_watch_progress(&m.watch, m.runtime_min),
    };
    set_images(c, m.poster, m.fanart, m.clearlogo);
    bs_library_movie_free(&m);
    bs_library_movie_details_clear(&d);
    return true;
}

/* An Episode card: the Series' title and art, "S1·E1–E2 · Title" for the
 * Episodes on the same file, their runtimes summed. */
static bool episode_card(sqlite3 *db, const char *series_key, const bs_library_episodes *eps, size_t index,
                         bs_home_card *c)
{
    bs_library_series s;
    bs_library_series_details d;
    if (!bs_library_series_brief(db, series_key, &s, &d))
        return false;
    const bs_library_episode *ep = &eps->items[index];
    int last = ep->number, runtime = ep->runtime_min;
    for (size_t i = index + 1; ep->file_id && i < eps->count; i++) {
        const bs_library_episode *o = &eps->items[i];
        if (o->file_id != ep->file_id || o->season != ep->season)
            break;
        last = o->number;
        runtime += o->runtime_min;
    }
    char *code = last != ep->number ? bs_xasprintf("S%d·E%d–E%d", ep->season, ep->number, last)
                                    : bs_xasprintf("S%d·E%d", ep->season, ep->number);
    char *overview = episode_overview(db, ep->key);
    *c = (bs_home_card){
        .kind = BS_SUBJECT_EPISODE,
        .key = bs_xstrdup(ep->key),
        .series_key = bs_xstrdup(s.key),
        .title = bs_xstrdup(s.title),
        .label = ep->title && *ep->title ? bs_xasprintf("%s · %s", code, ep->title) : bs_xstrdup(code),
        .year = s.year,
        .runtime_min = runtime,
        .rating = d.rating,
        .certification = d.certification ? bs_xstrdup(d.certification) : NULL,
        .overview = overview ? overview : d.overview ? bs_xstrdup(d.overview) : NULL,
        .progress = bs_watch_progress(&ep->watch, runtime),
    };
    free(code);
    set_images(c, s.poster, s.fanart, s.clearlogo);
    bs_library_series_free(&s);
    bs_library_series_details_clear(&d);
    return true;
}

static void card_free(bs_home_card *c)
{
    free(c->key);
    free(c->series_key);
    free(c->title);
    free(c->label);
    free(c->certification);
    free(c->overview);
    for (int r = 0; r < BS_IMAGE_ROLE_COUNT; r++)
        free(c->images[r]);
}

void bs_home_rows_clear(bs_home_rows *rows)
{
    for (int r = 0; r < BS_HOME_ROW_COUNT; r++) {
        for (size_t i = 0; i < rows->rows[r].count; i++)
            card_free(&rows->rows[r].cards[i]);
        free(rows->rows[r].cards);
    }
    *rows = (bs_home_rows){0};
}

bool bs_home_rows_load(sqlite3 *db, int64_t now_ms, int64_t missing_grace_ms, bs_home_rows *out)
{
    *out = (bs_home_rows){.next_change_ms = -1};
    bs_library_activity act;
    if (!bs_library_activity_load(db, now_ms, &act))
        return false;
    out->library_empty = act.movie_count == 0 && act.series_count == 0;

    bs_home_movie_input *mi = bs_xcalloc(act.movie_count + 1, sizeof *mi);
    for (size_t i = 0; i < act.movie_count; i++) {
        const bs_library_movie_activity *m = &act.movies[i];
        mi[i] = (bs_home_movie_input){m->key, m->watch, m->times, bs_home_unplayable(db, BS_SUBJECT_MOVIE, m->key)};
    }

    bs_home_series_input *si = bs_xcalloc(act.series_count + 1, sizeof *si);
    for (size_t s = 0; s < act.series_count; s++) {
        const bs_library_series_activity *sa = &act.series[s];
        size_t n = sa->episodes.count;
        bool *unplayable = bs_xcalloc(n + 1, sizeof *unplayable);
        int64_t activity = sa->last_activity_ms;
        for (size_t e = 0; e < n; e++) {
            const bs_library_episode *ep = &sa->episodes.items[e];
            const bs_home_times *t = &sa->times[e];
            unplayable[e] = bs_home_unplayable(db, BS_SUBJECT_EPISODE, ep->key);
            /* Watch activity: becoming Watched, or a Resume Point being set. */
            if (t->watched_at_ms > activity)
                activity = t->watched_at_ms;
            if ((ep->watch.resume_ms > 0 || ep->watch.watched) && t->last_played_ms > activity)
                activity = t->last_played_ms;
        }
        si[s] = (bs_home_series_input){sa->key, sa->follow, activity, sa->episodes.items, sa->times, unplayable, n};
    }

    bs_home_picks *picks = bs_xcalloc(1, sizeof *picks);
    bs_home_decide(&(bs_home_input){missing_grace_ms, mi, act.movie_count, si, act.series_count}, now_ms, picks);
    out->next_change_ms = picks->next_change_ms;
    for (int r = 0; r < BS_HOME_ROW_COUNT; r++) {
        bs_home_row *row = &out->rows[r];
        row->cards = bs_xcalloc(picks->count[r] + 1, sizeof *row->cards);
        for (size_t i = 0; i < picks->count[r]; i++) {
            const bs_home_pick *p = &picks->items[r][i];
            bs_home_card *c = &row->cards[row->count];
            const bs_library_series_activity *sa = p->kind == BS_SUBJECT_MOVIE ? NULL : &act.series[p->source];
            bool made = sa ? episode_card(db, sa->key, &sa->episodes, p->episode, c)
                           : movie_card(db, act.movies[p->source].key, c);
            if (made) {
                c->more = p->more;
                c->missing = p->missing;
                if (c->missing) {
                    const bs_library_episode *ep = &sa->episodes.items[p->episode];
                    free(c->label);
                    c->label = bs_xasprintf("S%d·E%d missing", ep->season, ep->number);
                }
                row->count++;
            }
        }
    }
    free(picks);

    for (size_t s = 0; s < act.series_count; s++)
        free((void *)si[s].unplayable);
    free(si);
    free(mi);
    bs_library_activity_clear(&act);
    return true;
}
