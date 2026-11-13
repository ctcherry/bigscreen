/* Glyph shelves in the text atlas; see atlas_alloc.h. */
#include "ui/atlas_alloc.h"

#include <string.h>

void bs_atlas_alloc_init(bs_atlas_alloc *a, int size, int gap)
{
    memset(a, 0, sizeof *a);
    a->size = size;
    a->gap = gap;
}

/* Close heights share shelves, so an emptied shelf suits the glyphs that
 * come next: steps of 4 px up to 48, then 8. */
int bs_atlas_alloc_class(int h)
{
    if (h <= 0)
        return 0;
    return h <= 48 ? (h + 3) & ~3 : (h + 7) & ~7;
}

/* Shelves [i, j) give way to `n` new ones (kept in y order). */
static void splice(bs_atlas_alloc *a, int i, int j, const bs_atlas_shelf *add, int n)
{
    memmove(&a->shelves[i + n], &a->shelves[j], sizeof *a->shelves * (size_t)(a->count - j));
    memcpy(&a->shelves[i], add, sizeof *add * (size_t)n);
    a->count += n - (j - i);
}

/* The longest-unused run of shelves from i down, not used in `frame`,
 * spanning at least `need` rows (free rows below the last shelf count
 * too): its end (exclusive) in *j and the rows in *span; the run's most
 * recent use, or -1 if there is none from i. */
static long run_from(const bs_atlas_alloc *a, int i, int need, long frame, int *j, int *span)
{
    long newest = 0;
    int y0 = a->shelves[i].y;
    for (int k = i; k < a->count; k++) {
        const bs_atlas_shelf *s = &a->shelves[k];
        if (s->used >= frame)
            return -1;
        newest = s->used > newest ? s->used : newest;
        bool last = k + 1 == a->count;
        int rows = (last ? a->size : s->y + s->h + a->gap) - y0;
        if (rows >= need) {
            *j = k + 1;
            *span = last ? a->size - y0 : rows;
            return newest;
        }
    }
    return -1;
}

bool bs_atlas_alloc_place(bs_atlas_alloc *a, int w, int h, long frame, bool may_empty, bs_atlas_place *out)
{
    int c = bs_atlas_alloc_class(h);
    if (w + a->gap > a->size || c + a->gap > a->size)
        return false;
    /* A shelf of this class with room. */
    for (int i = 0; i < a->count; i++) {
        bs_atlas_shelf *s = &a->shelves[i];
        if (s->h == c && s->x + w + a->gap <= a->size) {
            *out = (bs_atlas_place){s->x, s->y, 0, 0};
            s->x += w + a->gap;
            if (frame > s->used) /* a placement ahead of need (frame 0) leaves a drawn shelf's age alone */
                s->used = frame;
            return true;
        }
    }
    /* A new shelf. */
    if (a->count < BS_ATLAS_MAX_SHELVES && a->next_y + c + a->gap <= a->size) {
        a->shelves[a->count++] = (bs_atlas_shelf){.y = a->next_y, .h = c, .x = w + a->gap, .used = frame};
        *out = (bs_atlas_place){0, a->next_y, 0, 0};
        a->next_y += c + a->gap;
        return true;
    }
    if (!may_empty)
        return false;
    /* Empty the shelf used longest ago, not in this frame: one of this
     * class if there is one, else the lowest that fits. */
    int pick = -1;
    for (int i = 0; i < a->count; i++) {
        const bs_atlas_shelf *s = &a->shelves[i];
        if (s->used >= frame || s->h < c)
            continue;
        if (pick < 0) {
            pick = i;
            continue;
        }
        const bs_atlas_shelf *p = &a->shelves[pick];
        bool s_exact = s->h == c, p_exact = p->h == c;
        if (s_exact != p_exact ? s_exact : s->h != p->h ? s->h < p->h : s->used < p->used)
            pick = i;
    }
    if (pick >= 0) {
        bs_atlas_shelf *s = &a->shelves[pick];
        *out = (bs_atlas_place){0, s->y, s->y, s->y + s->h + a->gap};
        /* A taller shelf becomes one of this class, as a merge does, so the
         * next glyphs of the class fill it instead of each emptying another
         * shelf (UR-11); what is left below is a shelf of its own when it
         * is more than the gap. */
        int rest = s->h - c;
        if (rest > 0 && (rest <= a->gap || a->count < BS_ATLAS_MAX_SHELVES)) {
            bs_atlas_shelf add[2] = {{.y = s->y, .h = c, .x = w + a->gap, .used = frame}};
            int n = 1;
            if (rest > a->gap)
                add[n++] = (bs_atlas_shelf){.y = s->y + c + a->gap, .h = rest - a->gap, .x = 0, .used = 0};
            splice(a, pick, pick + 1, add, n);
            return true;
        }
        s->x = w + a->gap;
        s->used = frame;
        return true;
    }
    /* No one shelf is tall enough: merge the run of neighbours used
     * longest ago into one of this class (and what is left of the run). */
    int best = -1, best_j = 0, best_span = 0;
    long best_used = 0;
    for (int i = 0; i < a->count; i++) {
        int j, span;
        long used = run_from(a, i, c + a->gap, frame, &j, &span);
        if (used >= 0 && (best < 0 || used < best_used)) {
            best = i, best_j = j, best_span = span, best_used = used;
        }
    }
    if (best < 0)
        return false;
    int y0 = a->shelves[best].y;
    bool to_bottom = best_j == a->count;
    bs_atlas_shelf add[2] = {{.y = y0, .h = c, .x = w + a->gap, .used = frame}};
    int n = 1, rest = best_span - (c + a->gap);
    if (to_bottom) {
        a->next_y = y0 + c + a->gap; /* the rows below are free again */
    } else if (rest > a->gap) {
        add[n++] = (bs_atlas_shelf){.y = y0 + c + a->gap, .h = rest - a->gap, .x = 0, .used = 0};
    }
    splice(a, best, best_j, add, n);
    *out = (bs_atlas_place){0, y0, y0, y0 + best_span};
    return true;
}

void bs_atlas_alloc_touch(bs_atlas_alloc *a, int y, long frame)
{
    int lo = 0, hi = a->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        bs_atlas_shelf *s = &a->shelves[mid];
        if (y < s->y)
            hi = mid - 1;
        else if (y >= s->y + s->h + a->gap)
            lo = mid + 1;
        else {
            s->used = frame;
            return;
        }
    }
}
