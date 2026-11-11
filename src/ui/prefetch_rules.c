/* Which art the painters prefetch; see prefetch_rules.h. */
#include "ui/prefetch_rules.h"

#include <math.h>

void bs_prefetch_note(bs_prefetch_track *t, float target, float jump, double now_ms)
{
    if (!t->have) {
        t->have = true;
        t->target = target;
        return;
    }
    float delta = target - t->target;
    if (fabsf(delta) < 1e-3f)
        return;
    t->target = target;
    int s = delta > 0 ? 1 : -1;
    if (fabsf(delta) > jump) {
        t->dir = s;
        t->run = 0;
        t->resets++;
    } else if (s != bs_prefetch_dir(t)) {
        t->dir = s;
        t->run = 1;
        t->resets++;
    } else {
        t->dir = s;
        t->run = t->run > 0 && now_ms - t->last_ms <= BS_PREFETCH_RUN_GAP_MS ? t->run + 1 : 1;
    }
    t->last_ms = now_ms;
}

int bs_prefetch_dir(const bs_prefetch_track *t) { return t->dir < 0 ? -1 : 1; }

bool bs_prefetch_running(const bs_prefetch_track *t, double now_ms)
{
    return t->run >= BS_PREFETCH_RUN_MOVES && now_ms - t->last_ms <= BS_PREFETCH_RUN_LINGER_MS;
}

int bs_prefetch_ahead(const bs_prefetch_track *t, const bs_prefetch_reach *r, int visible, double now_ms)
{
    float screens = bs_prefetch_running(t, now_ms) ? r->run_screens : r->screens;
    int n = (int)ceilf((float)(visible > 0 ? visible : 1) * screens - 1e-3f);
    return n > r->min_ahead ? n : r->min_ahead;
}

int bs_prefetch_slots(const bs_prefetch_track *t, const bs_prefetch_reach *r, int first, int last, int count,
                      double now_ms, int *out, int max)
{
    if (count <= 0 || last < first || max <= 0)
        return 0;
    int dir = bs_prefetch_dir(t);
    /* At an end (Home, End, a new search), the only way is back. */
    if ((dir > 0 && last >= count - 1) || (dir < 0 && first <= 0))
        dir = -dir;
    int ahead = bs_prefetch_ahead(t, r, last - first + 1, now_ms);
    int n = 0;
    /* Ahead from the leading edge, then behind from the trailing one. */
    int lead = dir > 0 ? last : first, trail = dir > 0 ? first : last;
    for (int i = 1; i <= ahead && n < max; i++) {
        int s = lead + dir * i;
        if (s < 0 || s >= count)
            break;
        out[n++] = s;
    }
    for (int i = 1; i <= r->behind && n < max; i++) {
        int s = trail - dir * i;
        if (s < 0 || s >= count)
            break;
        out[n++] = s;
    }
    return n;
}

int bs_prefetch_in_view(const bs_prefetch_track *t, int first, int last, int i)
{
    return bs_prefetch_dir(t) > 0 ? last - i : first + i;
}

bool bs_prefetch_drop_decoded(uint64_t frame, uint64_t last_wanted, bool shown)
{
    return !shown && last_wanted + BS_PREFETCH_KEEP_FRAMES < frame;
}

int bs_prefetch_near(const bs_prefetch_track *t, int first, int last, int count)
{
    if (count <= 0 || last < first)
        return 0;
    int dir = bs_prefetch_dir(t);
    if ((dir > 0 && last >= count - 1) || (dir < 0 && first <= 0))
        dir = -dir;
    int room = dir > 0 ? count - 1 - last : first;
    return room < BS_PREFETCH_NEAR_SLOTS ? (room > 0 ? room : 0) : BS_PREFETCH_NEAR_SLOTS;
}

bool bs_prefetch_deep_may_start(int deep_busy, int loaders)
{
    return deep_busy < (loaders > 1 ? loaders - 1 : 1);
}

int bs_prefetch_preempt(int queued, int max, int wanted, int deep_queued)
{
    int short_by = queued + wanted - max;
    if (short_by <= 0)
        return 0;
    return short_by < deep_queued ? short_by : deep_queued;
}

bool bs_prefetch_directed(int env, int fb_w, int fb_h)
{
    return env >= 0 ? env == 1 : (long)fb_w * fb_h <= BS_PREFETCH_AUTO_MAX_PIXELS;
}
