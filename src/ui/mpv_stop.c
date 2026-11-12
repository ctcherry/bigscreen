/* When a stopped mpv counts as stuck; see mpv_stop.h. */
#include "ui/mpv_stop.h"

#include <stdio.h>
#include <string.h>

uint64_t bs_mpv_stop_sent(bs_mpv_stop *s, int64_t now_ns)
{
    if (!s->stopping) {
        s->stopping = true;
        s->stop_ns = now_ns;
    }
    return ++s->probe;
}

void bs_mpv_stop_looked(bs_mpv_stop *s, int64_t now_ns) { s->looked_ns = now_ns; }

void bs_mpv_stop_end_file(bs_mpv_stop *s) { s->stopping = false; }

bool bs_mpv_stop_probe_answer(bs_mpv_stop *s, uint64_t probe, bool no_file)
{
    if (!s->stopping || !no_file || probe != s->probe)
        return false;
    s->stopping = false;
    return true;
}

bool bs_mpv_stop_stuck(const bs_mpv_stop *s, int64_t now_ns)
{
    return s->stopping && now_ns - s->stop_ns > BS_MPV_STOP_STUCK_NS;
}

bs_mpv_stop_wait_result bs_mpv_stop_wait(bs_mpv_stop *s, const bs_mpv_stop_queue *q)
{
    bs_mpv_stop_wait_result r = {0};
    if (!s->stopping)
        return r;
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
        bs_mpv_stop_event ev = q->next(q->self, timeout);
        now = q->now_ns(q->self);
        if (ev != BS_MPV_STOP_EV_NONE)
            r.events++;
        if (ev == BS_MPV_STOP_EV_END_FILE || ev == BS_MPV_STOP_EV_NO_FILE) {
            s->stopping = false; /* "no file" comes only for the latest probe */
        } else if (late && (ev == BS_MPV_STOP_EV_NONE || ++late_events > BS_MPV_STOP_LATE_EVENTS)) {
            r.stuck = true;
            break;
        }
    }
    r.listened_ns = now - start;
    return r;
}

void bs_mpv_stop_abandoned(bs_mpv_stop *s, int64_t now_ns, const char *why, const bs_mpv_stop_wait_result *wait)
{
    if (s->abandoned < BS_MPV_STOP_RECORDS)
        s->records[s->abandoned] = (bs_mpv_stop_record){.why = why,
                                                        .at_ns = now_ns,
                                                        .stop_age_ns = now_ns - s->stop_ns,
                                                        .listened_ns = wait ? wait->listened_ns : 0,
                                                        .events = wait ? wait->events : 0};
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
    int len = snprintf(out, size, "%zu mpv instance(s) stuck on the Media Share are left to the process exit:", n);
    for (size_t i = s->reported; i < s->abandoned && len >= 0 && (size_t)len < size; i++) {
        if (i >= BS_MPV_STOP_RECORDS) {
            len += snprintf(out + len, size - (size_t)len, " and %zu more", s->abandoned - i);
            break;
        }
        const bs_mpv_stop_record *r = &s->records[i];
        char listened[96] = "";
        if (r->listened_ns > 0 || r->events)
            snprintf(listened, sizeof listened, ", %.1f s of it read at quit (%zu events, no end of file)",
                     (double)r->listened_ns / 1e9, r->events);
        char ago[48] = "";
        if (now_ns - r->at_ns >= 50000000)
            snprintf(ago, sizeof ago, " %.1f s ago", (double)(now_ns - r->at_ns) / 1e9);
        len += snprintf(out + len, size - (size_t)len, "%s #%zu left %s%s, %.1f s after its stop%s",
                        i > s->reported ? ";" : "", i + 1, r->why, ago, (double)r->stop_age_ns / 1e9, listened);
    }
    s->reported = s->abandoned;
    return true;
}
