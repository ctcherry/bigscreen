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

bool bs_atlas_alloc_place(bs_atlas_alloc *a, int w, int h, long frame, bs_atlas_place *out)
{
    int c = bs_atlas_alloc_class(h);
    if (w + a->gap > a->size || c + a->gap > a->size)
        return false;
    /* A shelf of this class with room. */
    for (int i = 0; i < a->count; i++) {
        bs_atlas_shelf *s = &a->shelves[i];
        if (s->h == c && s->x + w + a->gap <= a->size) {
            *out = (bs_atlas_place){s->x, s->y, i, -1};
            s->x += w + a->gap;
            s->used = frame;
            return true;
        }
    }
    /* A new shelf. */
    if (a->count < BS_ATLAS_MAX_SHELVES && a->next_y + c + a->gap <= a->size) {
        bs_atlas_shelf *s = &a->shelves[a->count];
        *s = (bs_atlas_shelf){.y = a->next_y, .h = c, .x = w + a->gap, .used = frame};
        a->next_y += c + a->gap;
        *out = (bs_atlas_place){0, s->y, a->count++, -1};
        return true;
    }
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
    if (pick < 0)
        return false;
    bs_atlas_shelf *s = &a->shelves[pick];
    s->x = w + a->gap;
    s->used = frame;
    *out = (bs_atlas_place){0, s->y, pick, pick};
    return true;
}

void bs_atlas_alloc_touch(bs_atlas_alloc *a, int shelf, long frame)
{
    if (shelf >= 0 && shelf < a->count)
        a->shelves[shelf].used = frame;
}
