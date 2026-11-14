/*
 * The headless App Core: all product behaviour, behind a small interface.
 *
 * It is single-threaded and event-driven. The platform loop (or a test)
 * feeds it Actions and port answers, asks for the next deadline, and calls
 * bs_core_tick once that deadline has passed. Time comes only from the
 * Clock port, files only from the fs port, and so on (see ports.h).
 */
#ifndef BS_CORE_H
#define BS_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/action.h"
#include "core/config.h"
#include "core/diag.h"
#include "core/input_mapper.h"
#include "core/pad_mapper.h"
#include "core/paths.h"
#include "core/ports.h"
#include "core/screen_model.h"
#include "core/startup.h"

typedef struct bs_core bs_core;

typedef struct bs_core_init {
    const bs_config *config; /* must outlive the core */
    const bs_ports *ports;   /* must outlive the core */
    const bs_dirs *dirs;
    /* Appended by ticket 20. Run the non-blocking startup checks
     * (background_checks.h) after the first screen appears and raise
     * Notices from them. Off by default so a test or a headless run isn't
     * surprised by their HTTP and probes. */
    bool run_background_checks;
    /* The blocking startup report (startup.h) the Error page lists. Only
     * read when `config` is NULL. */
    const bs_check_report *startup_report;
    /* Appended by ticket 22: whether SDL knows a key name, for [keys]
     * validation. NULL = the hook set with bs_input_set_key_name_known. */
    bs_key_name_known_fn key_name_known;
} bs_core_init;

/* Opens catalog.db (cache dir) and state.db (data dir), creating the dirs
 * and applying migrations. Returns NULL and adds an error to `diags` on
 * failure.
 *
 * With `config` NULL the core opens in error mode instead: no stores, no
 * sync, and the Error page (screens/error_page.c) as its only screen,
 * listing the failures in `startup_report`. Try again there sets the
 * model's retry_requested; the platform loop then starts over (re-reads the
 * config, re-runs the blocking checks) and replaces the core. */
bs_core *bs_core_open(const bs_core_init *init, bs_diags *diags);
/* Which core this is: 1 for the first opened, counting up, never repeated
 * (unlike its address, which a core opened after another closed may well
 * reuse: ticket 234). 0 for NULL. */
uint64_t bs_core_id(const bs_core *core);
/* Opens the core for what startup found: the real core when the blocking
 * checks passed (and its stores opened), else one in error mode listing the
 * failures. Never NULL. `startup` (and its config) must outlive the core.
 * The CLI uses this at launch and again for Try again. */
bs_core *bs_core_open_for_startup(const bs_startup *startup, const bs_ports *ports, const bs_dirs *dirs,
                                  bool run_background_checks);
/* The app is closing (ticket 55): ends a playback session, whatever
 * overlay is open over it, while the Player, the Display adapter and the
 * art workers can still take the commands. Every exit path calls it before
 * tearing anything down (the window's loop as it ends, the CLI after the
 * window); bs_core_close then has no session left to end. Again is
 * harmless. */
void bs_core_closing(bs_core *core);
void bs_core_close(bs_core *core);

/* An Action from the Input Mapper (see action.h). */
void bs_core_on_action(bs_core *core, const bs_action_event *event);

/* A raw key edge from a keyboard or remote (an OS repeat marked): the Input
 * Mapper turns it into Actions, with repeat and long-press on the core's
 * deadlines. Time is the Clock port's. */
void bs_core_on_key(bs_core *core, const bs_raw_key *key);
/* The window lost the keyboard (SDL_EVENT_WINDOW_FOCUS_LOST): every held
 * key is let go of, so a release that never comes can't leave one stuck or
 * fire a long-press Menu. */
void bs_core_release_keys(bs_core *core);
/* A held button from a source that has no key name (the pad, ticket 23):
 * PRESS now, REPEAT while held, RELEASE on up. `source` identifies the
 * button ("pad0:dpad_up"). Not for pad A, which sends a PRESS Action. */
void bs_core_on_held_action(bs_core *core, const char *source, bs_action action, bool down);
/* A held Action going down that its sender lets go of by watching the
 * model between ticks (the bench's guarded holds, ticket 235): at most one
 * REPEAT a tick (bs_input_mapper_on_held_watched). Let go with
 * bs_core_on_held_action(..., false). */
void bs_core_on_held_action_watched(bs_core *core, const char *source, bs_action action);

/* Ticket 23. A gamepad event (pad_mapper.h has the fixed layout): held
 * buttons and the left stick go through the Input Mapper's repeat, A, B, Y,
 * ☰ and View act at once, X deletes in Search, LT/RT step a letter in the
 * Movies and Series grids or a chapter in playback. Works on the Error page
 * whatever [keys] says. */
void bs_core_on_pad(bs_core *core, const bs_raw_pad *event);

/* Ticket 23: the mouse. The loop hit-tests the pointer against the rects
 * the renderer drew last (ui/hit.h) and passes what is under it.
 *
 * A target is a (section, item) of the model: of model->sections, or of
 * model->overlay.sections when `overlay` is set (a target of the other
 * layer is ignored). section BS_TARGET_RAIL = the rail's entry `item`;
 * section -1 = nothing under the pointer. */
#define BS_TARGET_NONE (-1)
#define BS_TARGET_RAIL (-2)
typedef struct bs_pointer_target {
    bool overlay;
    int section;
    int item;
} bs_pointer_target;

typedef enum bs_mouse_kind {
    BS_MOUSE_MOVED, /* the mouse itself moved: focus follows it */
    BS_MOUSE_CLICK, /* left button: focus there, then select (in playback with nothing under it: select) */
    BS_MOUSE_RIGHT, /* the Menu, for what is under the pointer */
    BS_MOUSE_BACK,  /* the side (X1) button */
    BS_MOUSE_WHEEL, /* scrolls the rows, grid or list under the pointer */
} bs_mouse_kind;

/* Windows ticket 47: an edge zone of a card row (Home's), the strip at
 * either end of the row that scrolls it while the pointer rests there
 * (BS_EDGE_* in tunables.h). dir 0 = not in one; -1 the left zone, +1 the
 * right. `item` is the card a first step brings into view; each further
 * step brings the next. Zones exist only where the row has more that way. */
typedef struct bs_pointer_edge {
    int dir;
    int section; /* of model->sections (never the overlay's) */
    int item;
} bs_pointer_edge;

typedef struct bs_raw_mouse {
    bs_mouse_kind kind;
    bs_pointer_target target;
    /* Notches, fractions too (smooth wheels, touchpads: the core adds them
     * up to whole steps); y > 0 = away from the Household (up), x > 0 = right. */
    float wheel_x, wheel_y;
    bs_pointer_edge edge; /* Windows ticket 47: BS_MOUSE_MOVED only; in a zone, hover doesn't move focus */
} bs_raw_mouse;

void bs_core_on_mouse(bs_core *core, const bs_raw_mouse *event);
/* Moves focus to a target (as above, on the top screen's layer) if that
 * screen lets it; true when focus is there now. Screens implement
 * bs_screen_ops.on_focus; the rail takes it beside a section's root. */
bool bs_core_focus(bs_core *core, const bs_pointer_target *target);

/* Typed text (UTF-8) from a physical keyboard, while the model's
 * `wants_text` is set; otherwise ignored. */
void bs_core_on_text(bs_core *core, const char *utf8);

/* Answers from asynchronous ports, delivered on the core's thread. */
void bs_core_on_player_event(bs_core *core, const bs_player_event *event);
void bs_core_on_display_result(bs_core *core, bool applied);
/* The Display went away, or came back (ticket 17), by name. */
void bs_core_on_display_gone(bs_core *core, const char *name);
void bs_core_on_display_back(bs_core *core, const char *name);
/* The Display stayed, but its mode changed with no request of ours in
 * flight (ticket 241): `mode` is the one it has now. */
void bs_core_on_display_mode_changed(bs_core *core, const char *name, const bs_display_mode *mode);
/* The loop can show nothing: the output stopped presenting (Wayland: a frame
 * callback unanswered for BS_PACE_STALL_MS), or the window is hidden,
 * minimised or on a display that is off. `why` is a static string, for the
 * log. Not for a lost Display: the core has that from the Display port.
 * Saying it twice changes only `why`. A core starts out "presenting". */
void bs_core_on_not_presenting(bs_core *core, const char *why);
/* It can again. Does nothing if the core wasn't told otherwise. */
void bs_core_on_presenting(bs_core *core);
/* The answer to an HTTP port `start` with this id. The core reads it (and
 * may take its body, leaving NULL); the caller clears it afterwards. */
void bs_core_on_http_response(bs_core *core, uint64_t id, bs_http_response *response);
/* The answer to an fs port `probe_start` with this id (ticket 20): the
 * file's error and the share's state (ports.h). */
void bs_core_on_fs_result(bs_core *core, uint64_t id, const bs_fs_probe_result *result);

/* The read-only Screen Model (see screen_model.h), rebuilt if anything
 * changed. Valid until the next call into the core. */
const bs_screen_model *bs_core_model(bs_core *core);

/* For `--bench` (ticket 85): rows of the Household's state written to
 * state.db since the core opened (Watch State and Resume Points, follows,
 * grid sort and filter, track choices; not a Catalog Sync's sightings).
 * The bench fails a run that moved it. 0 in error mode. */
uint64_t bs_core_household_writes(const bs_core *core);
/* For `--bench` (ticket 85): a grid's saved sort and filter, as it opens
 * with them; `grid` is "movies" or "series". `az`: sorted A–Z;
 * `sort_label` "A–Z", "Recently Added", ... False in error mode (no
 * stores). */
bool bs_core_grid_saved(bs_core *core, const char *grid, bool *az, const char **sort_label, bool *unwatched_only);
/* For `--sync-once` (Codex PX-7): whether each Catalog Source has a sync
 * stored since the core opened, with no failed check after it. False in
 * error mode (the stores didn't open, so the core is the Error page), or
 * when a source's sync failed (a 401, a 500, a reply that couldn't be
 * stored) or never ended; *why (if not NULL) then gives one sentence,
 * valid until the next call. Art isn't counted. */
bool bs_core_sync_ok(bs_core *core, const char **why);

/* Clock-port monotonic ms of the next timer or animation deadline, or -1
 * for none. Opening the core schedules the startup light sync for "now",
 * so the first tick runs it. */
int64_t bs_core_next_deadline_ms(const bs_core *core);
/* Runs whatever is due at the Clock port's current time. */
void bs_core_tick(bs_core *core);

#endif
