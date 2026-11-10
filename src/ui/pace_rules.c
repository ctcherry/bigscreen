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

bool bs_pace_skip_flush(bool *prev, bool spanned)
{
    bool skip = spanned && *prev;
    *prev = spanned;
    return skip;
}
