/* The texture cache's scheduling rules; see texture_sched.h. */
#include "ui/texture_sched.h"

#include "ui/prefetch_rules.h"
#include "ui/texture_rules.h"

bs_texsched_list bs_texsched_list_for(bool visible, bool loadable, bool on_now, bool on_soon)
{
    if (!loadable || on_now)
        return BS_TEXSCHED_LIST_NONE;
    if (visible)
        return BS_TEXSCHED_LIST_NOW;
    return on_soon ? BS_TEXSCHED_LIST_NONE : BS_TEXSCHED_LIST_SOON;
}

/* A queued job goes before another: on screen first (in the order they
 * were), then prefetches by rank. */
static bool job_before(const bs_texsched_item *a, const bs_texsched_item *b)
{
    if (a->soon != b->soon)
        return !a->soon;
    return a->soon && a->rank < b->rank;
}

size_t bs_texsched_order_jobs(bs_texsched_item *const *jobs, size_t n, uint64_t frame, size_t *order)
{
    size_t kept = 0;
    for (size_t i = 0; i < n; i++) {
        bs_texsched_item *e = jobs[i];
        if (e->last_wanted != frame)
            continue; /* cancelled */
        if (e->soon && e->drawn == frame + 1)
            e->soon = false; /* on screen now */
        order[kept++] = i;
    }
    for (size_t i = 1; i < kept; i++) { /* stable */
        size_t k = order[i], j = i;
        while (j > 0 && job_before(jobs[k], jobs[order[j - 1]])) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = k;
    }
    return kept;
}

size_t bs_texsched_visible_order(const bs_texsched_item *const *now, size_t n, uint64_t frame, size_t *order)
{
    size_t k = 0;
    for (size_t i = 0; i < n; i++) /* drawn this frame, its art not loaded */
        if (now[i]->drawn == frame + 1)
            order[k++] = i;
    for (size_t i = 0; i < n; i++) /* only asked for */
        if (now[i]->drawn != frame + 1)
            order[k++] = i;
    return k;
}

size_t bs_texsched_job_slot(const bs_texsched_item *const *jobs, size_t n, bool soon)
{
    if (soon)
        return n;
    size_t i = 0;
    while (i < n && !jobs[i]->soon)
        i++;
    return i;
}

bool bs_texsched_prefetch_open(int queued, unsigned shown_waiting)
{
    return queued < BS_TEXSCHED_SOON_SLOTS && shown_waiting == 0;
}

static size_t used_bytes(const bs_texsched_load *s)
{
    return s->resident_bytes + s->decoded_bytes + (size_t)s->queued * s->avg;
}

size_t bs_texsched_room_wanted(const bs_texsched_load *s)
{
    if (used_bytes(s) + s->avg <= s->cap)
        return 0;
    /* Eviction can't make room for decoded art piling up, only old textures. */
    size_t res = s->resident_bytes + (size_t)s->queued * s->avg + BS_TEXSCHED_ROOM_BATCH * s->avg;
    return res > s->cap ? res - s->cap : 0;
}

size_t bs_texsched_prefetch_room(const bs_texsched_load *s)
{
    size_t used = used_bytes(s);
    size_t room = used < s->cap ? s->cap - used : 0;
    size_t half = s->decoded_cap / 2;
    size_t decoded = s->decoded_bytes + (s->loop_uploads ? (size_t)s->queued * s->avg : 0);
    size_t droom = decoded < half ? half - decoded : 0;
    return room < droom ? room : droom;
}

int bs_texsched_prefetch_starts(int wanted, int queued, size_t room, size_t avg)
{
    int n = 0;
    while (n < wanted && queued + n < BS_TEXSCHED_SOON_SLOTS && room >= avg) {
        room -= avg;
        n++;
    }
    return n;
}

bool bs_texsched_upload_before(const bs_texsched_item *x, const bs_texsched_item *b, uint64_t frame, bool directed)
{
    if (!directed)
        return x->drawn > b->drawn || (x->drawn == b->drawn && x->last_wanted > b->last_wanted);
    bool xv = x->drawn >= frame, bv = b->drawn >= frame;
    if (xv != bv)
        return xv;
    if (x->last_wanted != b->last_wanted)
        return x->last_wanted > b->last_wanted;
    return x->rank < b->rank;
}

int bs_texsched_next_upload(const bs_texsched_item *const *waiting, size_t n, uint64_t frame, bool directed)
{
    if (n == 0)
        return -1;
    size_t best = 0;
    for (size_t i = 1; i < n; i++)
        if (bs_texsched_upload_before(waiting[i], waiting[best], frame, directed))
            best = i;
    return (int)best;
}

bs_texsched_gate bs_texsched_upload_gate(const bs_texsched_item *e, uint64_t frame, bool directed, size_t resident_bytes,
                                         size_t cap, bool pooled, bool may_make)
{
    if (directed && e->drawn < frame && resident_bytes + e->bytes > cap)
        return BS_TEXSCHED_WAIT_ROOM;
    if (!may_make && !pooled)
        return BS_TEXSCHED_WAIT_STORAGE;
    return BS_TEXSCHED_GO;
}

bs_texsched_storage bs_texsched_storage_step(bool first_step, double spent_ms, double budget_ms, double make_ms,
                                             double recent_ms, uint64_t made_frame, uint64_t frame)
{
    bs_texsched_storage s = {false, false};
    if (!first_step) {
        s.may_make = bs_fit_may_make_storage(false, spent_ms, budget_ms, recent_ms);
        return s;
    }
    uint64_t every = (uint64_t)(make_ms / budget_ms) + 1;
    if (every > BS_TEXSCHED_STARVE_FRAMES)
        every = BS_TEXSCHED_STARVE_FRAMES;
    s.alone = make_ms > budget_ms - spent_ms;
    s.may_make = bs_fit_may_make_storage(true, spent_ms, budget_ms, make_ms) &&
                 (!s.alone || made_frame + every <= frame + 1);
    return s;
}

/* Least wanted first: not on screen lately, then wanted longest ago, then
 * as listed. */
static bool less_wanted(const bs_texsched_item *const *w, size_t a, size_t b)
{
    if (w[a]->drawn != w[b]->drawn)
        return w[a]->drawn < w[b]->drawn;
    if (w[a]->last_wanted != w[b]->last_wanted)
        return w[a]->last_wanted < w[b]->last_wanted;
    return a < b;
}

size_t bs_texsched_prune_waiting(const bs_texsched_item *const *waiting, size_t n, uint64_t frame, bool directed,
                                 size_t decoded_bytes, size_t decoded_cap, bs_texsched_prune *verdict)
{
    size_t dropped = 0;
    for (size_t i = 0; i < n; i++) {
        const bs_texsched_item *e = waiting[i];
        verdict[i] = BS_TEXSCHED_KEEP;
        if (e->pinned)
            continue;
        if (bs_fit_stale(frame, e->last_wanted, BS_TEXSCHED_STALE_FRAMES))
            verdict[i] = BS_TEXSCHED_DROP_STALE;
        else if (directed && bs_prefetch_drop_decoded(frame, e->last_wanted, e->drawn >= e->queued_at))
            verdict[i] = BS_TEXSCHED_DROP_LEFT_WINDOW;
        if (verdict[i] != BS_TEXSCHED_KEEP) {
            decoded_bytes -= e->bytes < decoded_bytes ? e->bytes : decoded_bytes;
            dropped++;
        }
    }
    /* Still over the cap: the least wanted of what is kept, one at a time. */
    while (decoded_bytes > decoded_cap) {
        size_t least = n;
        for (size_t i = 0; i < n; i++)
            if (verdict[i] == BS_TEXSCHED_KEEP && (least == n || less_wanted(waiting, i, least)))
                least = i;
        if (least == n)
            break;
        verdict[least] = BS_TEXSCHED_DROP_OVER_CAP;
        decoded_bytes -= waiting[least]->bytes < decoded_bytes ? waiting[least]->bytes : decoded_bytes;
        dropped++;
    }
    return dropped;
}

/* Insertion sort of idx[0..n) by `before`; ties keep their order. */
typedef bool (*before_fn)(const bs_texsched_item *a, const bs_texsched_item *b);

static void sort_idx(const bs_texsched_item *const *items, size_t *idx, size_t n, before_fn before)
{
    for (size_t i = 1; i < n; i++) {
        size_t k = idx[i], j = i;
        while (j > 0 && before(items[k], items[idx[j - 1]])) {
            idx[j] = idx[j - 1];
            j--;
        }
        idx[j] = k;
    }
}

static bool wanted_longer_ago(const bs_texsched_item *a, const bs_texsched_item *b)
{
    return a->last_wanted < b->last_wanted;
}

/* Asked for longest ago, then farthest in the window (asked for last). */
static bool farther(const bs_texsched_item *a, const bs_texsched_item *b)
{
    if (a->last_wanted != b->last_wanted)
        return a->last_wanted < b->last_wanted;
    return a->rank > b->rank;
}

size_t bs_texsched_evict(const bs_texsched_item *const *resident, size_t n, uint64_t frame, bool directed,
                         uint64_t recent_frames, size_t resident_bytes, size_t cap, size_t *drop,
                         size_t *from_window)
{
    *from_window = 0;
    if (resident_bytes <= cap)
        return 0;
    size_t cand = 0;
    for (size_t i = 0; i < n; i++)
        if (resident[i]->last_wanted + 1 < frame && !resident[i]->pinned)
            drop[cand++] = i;
    sort_idx(resident, drop, cand, wanted_longer_ago);
    size_t dropped = 0;
    while (dropped < cand && resident_bytes > cap)
        resident_bytes -= resident[drop[dropped++]]->bytes;
    if (!directed || resident_bytes <= cap)
        return dropped;
    /* Still over: the window's prefetched art that hasn't been on screen
     * lately. Everything the first rule could take is gone, so what is
     * left was wanted in this frame or the last. */
    size_t first = dropped;
    cand = dropped;
    for (size_t i = 0; i < n; i++)
        if (resident[i]->last_wanted + 1 >= frame && resident[i]->drawn + recent_frames < frame + 1 &&
            !resident[i]->pinned)
            drop[cand++] = i;
    sort_idx(resident, drop + first, cand - first, farther);
    while (dropped < cand && resident_bytes > cap)
        resident_bytes -= resident[drop[dropped++]]->bytes;
    *from_window = dropped - first;
    return dropped;
}

size_t bs_texsched_make_room(const bs_texsched_item *const *resident, size_t n, uint64_t frame,
                             uint64_t recent_frames, size_t need, size_t *drop)
{
    size_t cand = 0;
    for (size_t i = 0; i < n; i++)
        if (resident[i]->last_wanted + recent_frames < frame && !resident[i]->pinned)
            drop[cand++] = i;
    sort_idx(resident, drop, cand, wanted_longer_ago);
    size_t freed = 0, dropped = 0;
    while (dropped < cand && freed < need)
        freed += resident[drop[dropped++]]->bytes;
    return dropped;
}

bs_texsched_loaded bs_texsched_accept(bool uploaded, bool has_pixels, bool recheck, bool too_small)
{
    if (uploaded || has_pixels)
        return too_small ? BS_TEXSCHED_AGAIN : uploaded ? BS_TEXSCHED_READY : BS_TEXSCHED_DECODED;
    return recheck ? BS_TEXSCHED_AGAIN : BS_TEXSCHED_MISSING;
}
