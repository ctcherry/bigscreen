#include "ui/hit.h"

#include <stdlib.h>

typedef struct hit {
    bs_pointer_target target;
    bs_rect r;
    int edge; /* an edge zone's dir (ticket 47); 0 = an item */
} hit;

static hit *hits;
static size_t hit_count, hit_cap;

void bs_hits_begin(void) { hit_count = 0; }

static void add_hit(bs_pointer_target t, bs_rect r, int edge)
{
    if (r.w <= 0 || r.h <= 0)
        return;
    if (hit_count == hit_cap) {
        size_t cap = hit_cap ? hit_cap * 2 : 128;
        hit *grown = realloc(hits, cap * sizeof *hits);
        if (!grown)
            return; /* the pointer just finds less */
        hits = grown;
        hit_cap = cap;
    }
    hits[hit_count++] = (hit){t, r, edge};
}

static void add(bs_pointer_target t, bs_rect r) { add_hit(t, r, 0); }

void bs_hit_item(const bs_screen_model *model, const bs_model_section *section, int item, bs_rect r)
{
    if (!section || item < 0)
        return;
    const bs_model_section *c = model->sections, *o = model->overlay.sections;
    if (c && section >= c && section < c + model->section_count)
        add((bs_pointer_target){.overlay = false, .section = (int)(section - c), .item = item}, r);
    else if (o && section >= o && section < o + model->overlay.section_count)
        add((bs_pointer_target){.overlay = true, .section = (int)(section - o), .item = item}, r);
}

void bs_hit_rail(int entry, bs_rect r) { add((bs_pointer_target){.section = BS_TARGET_RAIL, .item = entry}, r); }

bs_pointer_target bs_hits_find(float x, float y, bool overlay_active)
{
    for (size_t i = hit_count; i-- > 0;) {
        const hit *h = &hits[i];
        if (h->target.overlay != overlay_active || h->edge)
            continue;
        if (x >= h->r.x && x < h->r.x + h->r.w && y >= h->r.y && y < h->r.y + h->r.h)
            return h->target;
    }
    return (bs_pointer_target){.overlay = overlay_active, .section = BS_TARGET_NONE, .item = -1};
}

void bs_view_to_canvas(bs_view view, float px, float py, float *x, float *y)
{
    float s = view.scale > 0 ? view.scale : 1;
    *x = (px - view.off_x) / s;
    *y = (py - view.off_y) / s;
}

void bs_hit_edge(const bs_screen_model *model, const bs_model_section *section, int dir, int item, bs_rect r)
{
    const bs_model_section *c = model->sections;
    if (!section || !dir || item < 0 || !c || section < c || section >= c + model->section_count)
        return;
    add_hit((bs_pointer_target){.overlay = false, .section = (int)(section - c), .item = item}, r, dir < 0 ? -1 : 1);
}

bs_pointer_edge bs_hits_find_edge(float x, float y, bool overlay_active)
{
    for (size_t i = hit_count; !overlay_active && i-- > 0;) {
        const hit *h = &hits[i];
        if (h->target.overlay || !(x >= h->r.x && x < h->r.x + h->r.w && y >= h->r.y && y < h->r.y + h->r.h))
            continue;
        if (!h->edge)
            break; /* something drawn over the zone (the rail) */
        return (bs_pointer_edge){.dir = h->edge, .section = h->target.section, .item = h->target.item};
    }
    return (bs_pointer_edge){.dir = 0, .section = -1, .item = -1};
}
