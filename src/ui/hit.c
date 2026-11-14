#include "ui/hit.h"

#include <stdlib.h>

typedef struct hit {
    bs_pointer_target target;
    bs_rect r;
    int edge; /* an edge zone's dir (ticket 47); 0 = an item */
} hit;

static hit *hits;
static size_t hit_count, hit_cap;
static uint64_t hits_revision; /* the model they were drawn from */
static bs_rect clip;
static bool clipped;

void bs_hits_begin(uint64_t revision)
{
    hit_count = 0;
    hits_revision = revision;
    clipped = false;
}

void bs_hit_clip(const bs_rect *r)
{
    clipped = r != NULL;
    if (r)
        clip = *r;
}

/* r cut to the clip in force (US-7). */
static bs_rect cut(bs_rect r)
{
    if (!clipped)
        return r;
    float x0 = r.x > clip.x ? r.x : clip.x, y0 = r.y > clip.y ? r.y : clip.y;
    float x1 = r.x + r.w < clip.x + clip.w ? r.x + r.w : clip.x + clip.w;
    float y1 = r.y + r.h < clip.y + clip.h ? r.y + r.h : clip.y + clip.h;
    return (bs_rect){x0, y0, x1 - x0, y1 - y0};
}

static void add_hit(bs_pointer_target t, bs_rect r, int edge)
{
    r = cut(r);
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

/* Which of the n sections at `sections` `section` is, or -1. Found by
 * equality: comparing pointers into different arrays with < or >= is
 * undefined in C (Codex UG08), and the overlay's sections are a separate
 * allocation from the content's. There are at most a handful. */
static int section_index(const bs_model_section *section, const bs_model_section *sections, size_t n)
{
    for (size_t i = 0; sections && i < n; i++)
        if (section == &sections[i])
            return (int)i;
    return -1;
}

void bs_hit_item(const bs_screen_model *model, const bs_model_section *section, int item, bs_rect r)
{
    if (!section || item < 0)
        return;
    int i = section_index(section, model->sections, model->section_count);
    if (i >= 0) {
        add((bs_pointer_target){.overlay = false, .section = i, .item = item}, r);
        return;
    }
    i = section_index(section, model->overlay.sections, model->overlay.section_count);
    if (i >= 0)
        add((bs_pointer_target){.overlay = true, .section = i, .item = item}, r);
}

void bs_hit_rail(int entry, bs_rect r) { add((bs_pointer_target){.section = BS_TARGET_RAIL, .item = entry}, r); }

bs_pointer_target bs_hits_find(float x, float y, bool overlay_active, uint64_t revision)
{
    for (size_t i = revision == hits_revision ? hit_count : 0; i-- > 0;) {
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
    int i = section ? section_index(section, model->sections, model->section_count) : -1;
    if (!dir || item < 0 || i < 0)
        return;
    add_hit((bs_pointer_target){.overlay = false, .section = i, .item = item}, r, dir < 0 ? -1 : 1);
}

bs_pointer_edge bs_hits_find_edge(float x, float y, bool overlay_active, uint64_t revision)
{
    for (size_t i = revision == hits_revision ? hit_count : 0; !overlay_active && i-- > 0;) {
        const hit *h = &hits[i];
        if (h->target.overlay || !(x >= h->r.x && x < h->r.x + h->r.w && y >= h->r.y && y < h->r.y + h->r.h))
            continue;
        if (!h->edge)
            break; /* something drawn over the zone (the rail) */
        return (bs_pointer_edge){.dir = h->edge, .section = h->target.section, .item = h->target.item};
    }
    return (bs_pointer_edge){.dir = 0, .section = -1, .item = -1};
}
