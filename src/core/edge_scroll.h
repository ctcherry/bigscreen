/*
 * Mouse edge scroll (Windows ticket 47): the pointer resting in a card
 * row's edge zone (core.h, bs_pointer_edge) scrolls the row a card at a
 * time. Entering a zone starts the dwell (BS_EDGE_DWELL_MS); once it has
 * passed, focus steps to the card coming into view every BS_EDGE_STEP_MS
 * (the renderer slides the row so it shows) until the row's end. Leaving
 * the zone, any other mouse event, a key or a pad press stops it at once,
 * and so does a data change that reloads the content screen (Codex KS04:
 * the zone is a section index, and the rows may have moved).
 * Behaviour on the Clock port, so it lives in the core (ADR 0010).
 *
 * It also remembers whether focus last moved by the pointer, for the
 * model's focus_by_pointer.
 */
#ifndef BS_CORE_EDGE_SCROLL_H
#define BS_CORE_EDGE_SCROLL_H

#include <stdbool.h>
#include <stdint.h>

#include "core/core.h"

typedef struct bs_edge_scroll {
    bs_pointer_edge zone; /* dir 0 = the pointer is in none */
    int next_item;        /* the card the next step focuses */
    int64_t due_ms;       /* monotonic; the next step; -1 = none */
    bool pointer_focus;   /* focus last moved by the pointer */
} bs_edge_scroll;

void bs_edge_scroll_init(bs_edge_scroll *e);
/* A mouse move: true when the pointer is in a zone (it then moves no focus
 * itself). A new zone starts the dwell; moving within the same one keeps
 * it. Out of a zone it stops. */
bool bs_edge_scroll_on_move(bs_edge_scroll *e, const bs_pointer_edge *edge, int64_t now_ms);
/* Stops any scroll; with `keys` (a key, the pad, the wheel) focus counts as
 * moved by them from here on. */
void bs_edge_scroll_stop(bs_edge_scroll *e, bool keys);
int64_t bs_edge_scroll_deadline(const bs_edge_scroll *e);
/* Takes a due step. */
void bs_edge_scroll_tick(bs_core *core, bs_edge_scroll *e, int64_t now_ms);

#endif
