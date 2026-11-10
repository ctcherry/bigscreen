/* Pacing arithmetic; see pace_rules.h. */
#include "ui/pace_rules.h"

bool bs_pace_swap_spans_vblank(int64_t start, int64_t end, int64_t vblank, int64_t period)
{
    if (period <= 0 || end <= start)
        return false;
    /* The first vblank after `start`: floor division, so a `vblank` later
     * than `start` works too. */
    int64_t off = start - vblank;
    int64_t n = off / period;
    if (off % period < 0)
        n--;
    return vblank + (n + 1) * period <= end;
}

bool bs_pace_lie_feed(bs_pace_lie *l, double interval_ms, double period_ms)
{
    if (interval_ms < 0 || period_ms <= 0) {
        l->n = 0; /* a pause: the window starts over, the run of fast ones goes on */
        l->sum = 0;
        return false;
    }
    l->sum += interval_ms;
    if (++l->n < BS_PACE_LIE_FRAMES)
        return false;
    bool fast = l->sum / l->n < period_ms / BS_PACE_LIE_RATIO;
    l->n = 0;
    l->sum = 0;
    if (!fast) {
        l->fast = 0;
        l->reported = false;
        return false;
    }
    if (++l->fast < 2 || l->reported)
        return false;
    l->reported = true;
    return true;
}

bool bs_pace_skip_flush(bool *prev, bool spanned)
{
    bool skip = spanned && *prev;
    *prev = spanned;
    return skip;
}
