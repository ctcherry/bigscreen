/*
 * Screens are registered, not switched on. Each screen of the App Core
 * (Home, Movies grid, Series page, Error page, ...) lives in its own file,
 * src/core/screens/<name>.c, and defines one `const bs_screen_ops
 * bs_screen_<name>`. Adding a screen is: write that file, add one
 * BS_SCREEN(<name>) line to screen_list.h, and add the file to
 * src/core/meson.build. The core dispatches through bs_screen_table[].
 * The Movies and Series grids are one table-driven screen in poster_grid.c.
 *
 * A screen reads the stores only through Library Rules (core/library.h),
 * reaching them with the accessors in core/core_internal.h, keeps its own
 * focus in screen->state, and describes itself to the renderer only via
 * build_model. It never draws or touches the ports directly.
 *
 * The renderer's painters follow the same pattern; the Menu's entries are
 * rows of one table (core/menu.h).
 *
 * A screen must not keep a pointer to its own bs_screen: the core copies it
 * by value when it parks a section root.
 */
#ifndef BS_SCREEN_H
#define BS_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

#include "core/action.h"
#include "core/screen_model.h"
#include "core/screens/screen_kind.h"

typedef struct bs_core bs_core;

/* One entry on the screen stack: its kind plus per-screen state. */
typedef struct bs_screen {
    bs_screen_kind kind;
    void *state; /* owned by the screen's ops */
    /* bs_change bits that arrived while this screen was hidden (under another
     * screen, or parked). The core reloads it before it is shown again. */
    unsigned stale;
} bs_screen;

typedef struct bs_screen_ops {
    const char *name;
    /* Called when pushed; allocates screen->state from params. */
    void (*enter)(bs_core *core, bs_screen *screen, const void *params);
    /* Frees screen->state. */
    void (*leave)(bs_core *core, bs_screen *screen);
    /* Returns true if the screen consumed the Action (the core then
     * rebuilds the Screen Model). */
    bool (*on_action)(bs_core *core, bs_screen *screen, const bs_action_event *action);
    /* Called when the catalog or state changed and the change meets the
     * screen's reloads_on: at once for the content screen and an overlay
     * over it; for a screen that is hidden (under another, or parked) only
     * when it is shown again, before on_shown (ADR 0013). */
    void (*on_data_changed)(bs_core *core, bs_screen *screen);
    /* Adds this screen's stack entry with bs_model_push_screen. Called for
     * every screen on the stack, bottom first. NULL = kind only. */
    void (*build_stack_entry)(const bs_core *core, const bs_screen *screen, bs_screen_model *model);
    /* Fills the visible content (sections, items, focus) when on top. For
     * an overlay this builds into a scratch model whose sections, focus and
     * overlay title become the overlay part of the real one. */
    void (*build_model)(const bs_core *core, const bs_screen *screen, bs_screen_model *model);
    /* An overlay (Menu, Exit confirm) is drawn over the screen beneath it,
     * dimmed; that screen keeps building the sections and information area,
     * with its focus cleared while the overlay is up. Overlays never stack. */
    bool overlay;
    /* Appended by ticket 12: the screen also gets BS_ACTION_RELEASE events
     * (the playback screen, for hold-to-scrub and Shift). Releases reach
     * no other screen, nor the rail, Back or Menu handling. */
    bool wants_releases;
    /* Typed text for the content screen (Search); NULL = it takes none. */
    bool (*on_text)(bs_core *core, bs_screen *screen, const char *utf8);
    /* Appended by ticket 15. A section root with nothing to focus (empty
     * Home) returns false: the rail then holds focus beside it (when the
     * core opens, when the section is shown, after data changes) and
     * Right on the rail stays there. NULL = always true. */
    bool (*has_focus_target)(const bs_core *core, const bs_screen *screen);
    /* Appended by ticket 17: the screen is shown again (the content screen
     * after the one above it closed, or a parked section root brought
     * back). Home applies a row order it held while focus was in it.
     * NULL = nothing to do. */
    void (*on_shown)(bs_core *core, bs_screen *screen);
    /* Appended by ticket 23: the mouse put focus on item `item` of section
     * `section` (an index into the sections this screen built; `kind` is
     * that section's kind). Return true when focus is there now. Sections
     * the screen can't focus return false. NULL = the mouse can't move
     * focus here (it can still click what is focused). */
    bool (*on_focus)(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item);
    /* Appended by Windows ticket 54: the Household opened this section
     * root (from the rail or with "/"), even when it was showing already;
     * after enter or on_shown. Search selects its query. NULL = nothing. */
    void (*on_opened)(bs_core *core, bs_screen *screen);
    /* Appended by batch 12 (D-stalls): the bs_change bits (core_internal.h)
     * for which on_data_changed is worth calling. 0 = never. */
    unsigned reloads_on;
    /* Appended by batch 12 (D-stalls): no rail beside or over this screen
     * (playback, the Error page, "Getting your library…"). See
     * bs_core_rail_present. */
    bool no_rail;
    /* Appended by Codex KS01: the wall time (bs_core_wall_ms) at which what
     * this screen shows would change with only time passing (a Missing
     * card's grace period ending, an Unaired Episode's air time), as its
     * last load worked out; -1 = none. It is after the wall time of that
     * load. The core wakes then and sends BS_CHANGE_CLOCK, which the
     * screen lists in reloads_on. NULL = none. */
    int64_t (*next_change_ms)(const bs_screen *screen);
} bs_screen_ops;

/* Indexed by bs_screen_kind; NULL-terminated. */
extern const bs_screen_ops *const bs_screen_table[];

#endif
