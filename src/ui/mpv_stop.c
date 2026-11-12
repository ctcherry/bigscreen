/* When a stopped mpv counts as stuck; see mpv_stop.h. */
#include "ui/mpv_stop.h"

#include <stdio.h>
#include <string.h>

uint64_t bs_mpv_stop_sent(bs_mpv_stop *s, int64_t now_ns)
{
    if (!s->stopping) {
        s->stopping = true;
        s->stop_ns = now_ns;
        s->answering = false;
        s->life_ns = 0;
    }
    return ++s->probe;
}

void bs_mpv_stop_looked(bs_mpv_stop *s, int64_t now_ns) { s->looked_ns = now_ns; }

void bs_mpv_stop_heard(bs_mpv_stop *s, int64_t now_ns)
{
    if (s->stopping && s->looked_ns > s->stop_ns) {
        s->answering = true;
        s->life_ns = now_ns;
    }
}

void bs_mpv_stop_end_file(bs_mpv_stop *s) { s->stopping = false; }

bool bs_mpv_stop_probe_answer(bs_mpv_stop *s, uint64_t probe, bool no_file, int64_t now_ns)
{
    if (!s->stopping || probe != s->probe)
        return false;
    if (!no_file) { /* a file is ending, and the core answered */
        s->answering = true;
        s->life_ns = now_ns;
        return false;
    }
    s->stopping = false;
    return true;
}

bool bs_mpv_stop_stuck(const bs_mpv_stop *s, int64_t now_ns)
{
    return s->stopping && now_ns - s->stop_ns > BS_MPV_STOP_STUCK_NS;
}

/* An event read at now_ns, by name, into the first free kind or "more". */
static void tally_add(bs_mpv_stop_tally *t, const char *name, int64_t now_ns)
{
    t->events++;
    t->last_ns = now_ns;
    if (!name)
        name = "?";
    for (size_t i = 0; i < t->used; i++) {
        if (strncmp(t->kinds[i].name, name, sizeof t->kinds[i].name - 1) == 0) {
            t->kinds[i].count++;
            return;
        }
    }
    if (t->used == BS_MPV_STOP_KINDS) {
        t->more++;
        return;
    }
    snprintf(t->kinds[t->used].name, sizeof t->kinds[t->used].name, "%s", name);
    t->kinds[t->used++].count = 1;
}

void bs_mpv_stop_quit_log(bs_mpv_stop *s, const char *prefix, const char *text)
{
    size_t n = strlen(text);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r'))
        n--;
    snprintf(s->quit.last_log, sizeof s->quit.last_log, "[%s] %.*s", prefix, (int)n, text);
}

void bs_mpv_stop_tally_text(const bs_mpv_stop_tally *t, int64_t stop_ns, char *out, size_t size)
{
    if (!size)
        return;
    out[0] = '\0';
    if (!t->events)
        return;
    size_t len = 0;
    for (size_t i = 0; i < t->used && len < size; i++) {
        int n = snprintf(out + len, size - len, "%s%s x%zu", i ? ", " : "", t->kinds[i].name, t->kinds[i].count);
        len = n < 0 ? size : len + (size_t)n;
    }
    if (t->more && len < size) {
        int n = snprintf(out + len, size - len, ", +%zu more", t->more);
        len = n < 0 ? size : len + (size_t)n;
    }
    if (len < size) {
        int n = snprintf(out + len, size - len, ", the last %.1f s after the stop", (double)(t->last_ns - stop_ns) / 1e9);
        len = n < 0 ? size : len + (size_t)n;
    }
    if (t->last_log[0] && len < size)
        snprintf(out + len, size - len, ", the last log line \"%s\"", t->last_log);
}

bs_mpv_stop_wait_result bs_mpv_stop_wait(bs_mpv_stop *s, const bs_mpv_stop_queue *q)
{
    bs_mpv_stop_wait_result r = {0};
    if (!s->stopping)
        return r;
    s->quit = (bs_mpv_stop_tally){0};
    int64_t start = q->now_ns(q->self);
    /* Observed before the wait: the stop to the loop's last look. */
    int64_t seen = s->looked_ns > s->stop_ns ? s->looked_ns - s->stop_ns : 0;
    int64_t limit = start + BS_MPV_STOP_STUCK_NS - seen;
    size_t late_events = 0;
    int64_t now = start;
    while (s->stopping) {
        bool late = now >= limit;
        double timeout = late ? 0 : (double)(limit - now) / 1e9;
        if (timeout > BS_MPV_STOP_POLL_S)
            timeout = BS_MPV_STOP_POLL_S;
        const char *name = NULL;
        bs_mpv_stop_event ev = q->next(q->self, timeout, &name);
        now = q->now_ns(q->self);
        if (ev == BS_MPV_STOP_EV_NONE) {
            s->looked_ns = now; /* read to the end: what comes next is new */
        } else {
            r.events++;
            tally_add(&s->quit, name, now);
        }
        if (ev == BS_MPV_STOP_EV_END_FILE || ev == BS_MPV_STOP_EV_NO_FILE) {
            s->stopping = false; /* "no file" comes only for the latest probe */
            continue;
        }
        if (ev == BS_MPV_STOP_EV_OTHER)
            bs_mpv_stop_heard(s, now);
        if (late && (ev == BS_MPV_STOP_EV_NONE || ++late_events > BS_MPV_STOP_LATE_EVENTS)) {
            r.stuck = true;
            break;
        }
    }
    r.answering = s->answering;
    r.listened_ns = now - start;
    return r;
}

/* The core went silent: its last sign of life is over BS_MPV_STOP_SILENT_NS old at now_ns. */
static bool went_silent(const bs_mpv_stop *s, int64_t now_ns)
{
    return s->answering && now_ns - s->life_ns > BS_MPV_STOP_SILENT_NS;
}

/* Why the stop hasn't ended, as far as the evidence goes. */
static void verdict(bool answering, bool silent, int64_t life_age_ns, bool short_form, char *out, size_t size)
{
    if (answering && silent)
        snprintf(out, size, "its core went silent %.1f s after the stop", (double)life_age_ns / 1e9);
    else if (answering)
        snprintf(out, size, "its core %sstill answering %.1f s after the stop%s", short_form ? "" : "was ",
                 (double)life_age_ns / 1e9,
                 short_form ? " (a slow teardown?)" : ": a slow teardown, e.g. software 4K decode");
    else
        snprintf(out, size, "its core stopped answering%s",
                 short_form ? " (a read blocked on the Media Share?)" : ": a read blocked on the Media Share?");
}

void bs_mpv_stop_abandon_line(const bs_mpv_stop *s, int64_t now_ns, const char *why,
                              const bs_mpv_stop_wait_result *wait, char *out, size_t size)
{
    char read[640] = "";
    if (wait) {
        char what[512];
        bs_mpv_stop_tally_text(&s->quit, s->stop_ns, what, sizeof what);
        snprintf(read, sizeof read, "; %.1f s of that read at quit, %zu events, none the end of file%s%s",
                 (double)wait->listened_ns / 1e9, wait->events, what[0] ? ": " : "", what);
    }
    char because[128];
    verdict(s->answering, went_silent(s, now_ns), s->life_ns - s->stop_ns, false, because, sizeof because);
    snprintf(out, size, "mpv didn't finish stopping within %.1f s%s (%s): leaving that mpv behind %s",
             (double)(now_ns - s->stop_ns) / 1e9, read, because, why);
}

void bs_mpv_stop_abandoned(bs_mpv_stop *s, int64_t now_ns, const char *why, const bs_mpv_stop_wait_result *wait)
{
    if (s->abandoned < BS_MPV_STOP_RECORDS) {
        s->records[s->abandoned] = (bs_mpv_stop_record){.why = why,
                                                        .at_ns = now_ns,
                                                        .stop_age_ns = now_ns - s->stop_ns,
                                                        .listened_ns = wait ? wait->listened_ns : 0,
                                                        .events = wait ? wait->events : 0,
                                                        .answering = s->answering,
                                                        .life_age_ns = s->life_ns - s->stop_ns,
                                                        .silent = went_silent(s, now_ns)};
        if (wait)
            s->records[s->abandoned].read = s->quit;
    }
    s->abandoned++;
    s->stopping = false; /* the next handle has no stop */
}

bool bs_mpv_stop_detach(bs_mpv_stop *s)
{
    if (s->detached)
        return false;
    s->detached = true;
    return true;
}

void bs_mpv_stop_attach(bs_mpv_stop *s) { s->detached = false; }

bool bs_mpv_stop_summary(bs_mpv_stop *s, int64_t now_ns, char *out, size_t size)
{
    if (s->reported >= s->abandoned || !size)
        return false;
    size_t n = s->abandoned - s->reported;
    int len = snprintf(out, size, "%zu mpv instance(s) that didn't finish stopping are left to the process exit:", n);
    for (size_t i = s->reported; i < s->abandoned && len >= 0 && (size_t)len < size; i++) {
        if (i >= BS_MPV_STOP_RECORDS) {
            len += snprintf(out + len, size - (size_t)len, " and %zu more", s->abandoned - i);
            break;
        }
        const bs_mpv_stop_record *r = &s->records[i];
        char what[512];
        bs_mpv_stop_tally_text(&r->read, r->at_ns - r->stop_age_ns, what, sizeof what);
        char listened[640] = "";
        if (r->listened_ns > 0 || r->events)
            snprintf(listened, sizeof listened, ", %.1f s of it read at quit (%zu events%s%s, no end of file)",
                     (double)r->listened_ns / 1e9, r->events, what[0] ? ": " : "", what);
        char ago[48] = "";
        if (now_ns - r->at_ns >= 50000000)
            snprintf(ago, sizeof ago, " %.1f s ago", (double)(now_ns - r->at_ns) / 1e9);
        char because[96];
        verdict(r->answering, r->silent, r->life_age_ns, true, because, sizeof because);
        len += snprintf(out + len, size - (size_t)len, "%s #%zu left %s%s, %.1f s after its stop%s, %s",
                        i > s->reported ? ";" : "", i + 1, r->why, ago, (double)r->stop_age_ns / 1e9, listened,
                        because);
    }
    s->reported = s->abandoned;
    return true;
}
