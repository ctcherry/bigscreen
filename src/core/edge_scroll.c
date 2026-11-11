/* Mouse edge scroll on a card row; see edge_scroll.h. */
#include "core/edge_scroll.h"

#include "core/core_internal.h"
#include "core/log.h"
#include "core/tunables.h"

void bs_edge_scroll_init(bs_edge_scroll *e) { *e = (bs_edge_scroll){.due_ms = -1}; }

static bool same_zone(const bs_pointer_edge *a, const bs_pointer_edge *b)
{
    return a->dir == b->dir && a->section == b->section;
}

bool bs_edge_scroll_on_move(bs_edge_scroll *e, const bs_pointer_edge *edge, int64_t now_ms)
{
    if (!edge || edge->dir == 0 || edge->section < 0 || edge->item < 0) {
        bs_edge_scroll_stop(e, false);
        return false;
    }
    if (e->zone.dir != 0 && same_zone(&e->zone, edge))
        return true; /* still resting (or already scrolling) here */
    e->zone = *edge;
    e->zone.dir = edge->dir < 0 ? -1 : 1;
    e->next_item = edge->item;
    e->due_ms = now_ms + BS_EDGE_DWELL_MS;
    return true;
}

void bs_edge_scroll_stop(bs_edge_scroll *e, bool keys)
{
    e->zone = (bs_pointer_edge){0};
    e->due_ms = -1;
    if (keys)
        e->pointer_focus = false;
}

int64_t bs_edge_scroll_deadline(const bs_edge_scroll *e) { return e->zone.dir ? e->due_ms : -1; }

/* Focus on the zone's next card, if it is still a card of that row. */
static bool step(bs_core *core, bs_edge_scroll *e)
{
    if (bs_core_help_shown(core))
        return false;
    const bs_screen_model *m = bs_core_model(core);
    if (m->overlay.active || (size_t)e->zone.section >= m->section_count)
        return false;
    const bs_model_section *s = &m->sections[e->zone.section];
    if (s->kind != BS_SECTION_ROW || e->next_item < 0 || (size_t)e->next_item >= s->item_count)
        return false;
    bs_pointer_target t = {.overlay = false, .section = e->zone.section, .item = e->next_item};
    if (!bs_core_focus(core, &t))
        return false;
    e->pointer_focus = true;
    bs_core_model_changed(core);
    return true;
}

void bs_edge_scroll_tick(bs_core *core, bs_edge_scroll *e, int64_t now_ms)
{
    if (!e->zone.dir || e->due_ms < 0 || now_ms < e->due_ms)
        return;
    if (!step(core, e)) {
        /* The row's end, or the row went: rest without scrolling until the
         * pointer leaves the zone. */
        e->due_ms = -1;
        return;
    }
    BS_LOG_D("core", "edge scroll: row %d card %d", e->zone.section, e->next_item);
    e->next_item += e->zone.dir;
    e->due_ms = now_ms + BS_EDGE_STEP_MS;
}
