/*
 * The rail's behaviour. The rail is chrome across sections, not a screen:
 * it sits beside the section's root screen, and the core routes Actions
 * through it around the top screen (bs_core_on_action).
 *
 *   - Content screens say "not consumed" for Left at their leftmost column
 *     (and for Back at their top level); the core then moves focus to the
 *     rail. Right (or Select) on the rail returns to the screen's own
 *     remembered focus: the screen never saw the trip.
 *   - On the rail Up/Down move between entries and never wrap, Select opens
 *     the entry's section (the root screen it left, parked with its
 *     state), Back asks "Exit
 *     bigscreen?" (the exit_confirm screen, default No).
 *   - Search opened with "/" (Windows ticket 54) remembers the section it
 *     came from: Back on Search's root goes back to that section (its root,
 *     with its state kept) instead of to the rail. Opening any section from
 *     the rail forgets it.
 *   - A section opened by the Household (the rail, "/") hears so through
 *     its root's on_opened, even when it was showing already.
 *   - While an overlay (Exit confirm, the Menu) is on top the rail is left
 *     alone. The rail takes Left/Back only beside a section's root (depth
 *     1); deeper, Back pops one level (bs_core_on_action).
 */
#ifndef BS_CORE_RAIL_H
#define BS_CORE_RAIL_H

#include <stdbool.h>

#include "core/action.h"
#include "core/screen_model.h"
#include "core/screens/screen_kind.h"

typedef struct bs_core bs_core;

typedef struct bs_rail {
    int current; /* bs_rail_section whose root screen is showing */
    int cursor;  /* the entry under focus while focused */
    bool focused;
    /* Appended by Windows ticket 54: where Back on Search's root goes, when
     * "/" opened it (`search_back`). */
    bool search_back;
    int search_back_to;
} bs_rail;

/* The root screen of a section. */
bs_screen_kind bs_rail_screen_for(bs_rail_section section);

/* Opens a section from anywhere (the `/` Action): leaves the rail, pops
 * back to the section's root and shows it with its state kept. */
void bs_rail_select(bs_core *core, bs_rail *rail, bs_rail_section section);
/* The `/` Action: bs_rail_select(Search), remembering the section it came
 * from for Back (Windows ticket 54). */
void bs_rail_open_search(bs_core *core, bs_rail *rail);

/* Before the top screen sees the Action. True = the rail consumed it. */
bool bs_rail_on_action_before(bs_core *core, bs_rail *rail, const bs_action_event *event);
/* After the top screen declined it (Left at the edge, Back at top level). */
bool bs_rail_on_action_declined(bs_core *core, bs_rail *rail, const bs_action_event *event);
/* The mouse (ticket 23). Focus: puts the rail's cursor on `entry` (the
 * sections, then the "N notices" entry while there are Notices), only
 * beside a section's root and with no overlay up; false otherwise.
 * Activate: what Select on that entry does, from any depth (pops back to
 * the section's root, or opens the Notices page). */
bool bs_rail_focus(bs_core *core, bs_rail *rail, int entry);
bool bs_rail_activate(bs_core *core, bs_rail *rail, int entry);
/* Adds the rail to a freshly built model, and clears the content focus
 * while the rail holds it. */
void bs_rail_build_model(const bs_core *core, const bs_rail *rail, bs_screen_model *model);

#endif
