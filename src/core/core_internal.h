/*
 * What screens (src/core/screens/) may reach inside the core. Product rules
 * belong in Library Rules (core/library.h), which take the connection from
 * bs_core_library_db; screens never write SQL themselves.
 */
#ifndef BS_CORE_INTERNAL_H
#define BS_CORE_INTERNAL_H

#include <sqlite3.h>

#include "core/core.h"
#include "core/library.h"
#include "core/notices.h"
#include "core/screen_model.h"
#include "core/search_index.h"
#include "core/util.h"
#include "core/screens/screen_kind.h"

/* catalog.db with state.db attached as "state". */
sqlite3 *bs_core_library_db(const bs_core *core);
const bs_config *bs_core_config(const bs_core *core);
const bs_ports *bs_core_ports(const bs_core *core);
/* The host's path style, from the fs port (util.h). */
bs_path_style bs_core_path_style(const bs_core *core);
/* `path` as a person reads it, for Notices, pages and the log. Free it. */
char *bs_core_shown_path(const bs_core *core, const char *path);

/* The screen stack, for the rail and the screens that sit above a section.
 * Pushing or popping marks the Screen Model dirty. */
void bs_core_push_screen(bs_core *core, bs_screen_kind kind, const void *params);
void bs_core_pop_screen(bs_core *core);
/* A section switch from the rail: pops everything above the root, sets the
 * root aside, and brings back `kind`'s earlier root if there is one (so a
 * section keeps its grid position or Search query while bigscreen runs),
 * else pushes a fresh one. */
void bs_core_switch_section(bs_core *core, bs_screen_kind kind);
size_t bs_core_screen_depth(const bs_core *core);
/* Whether the section root (alone on the stack) has something to focus
 * (bs_screen_ops.has_focus_target); true when deeper. */
bool bs_core_root_has_focus_target(const bs_core *core);
/* An empty section root gives the rail focus (and back when it fills). */
void bs_core_rail_if_nothing_to_focus(bs_core *core);
/* The top screen's kind; the stack must not be empty. */
bs_screen_kind bs_core_top_kind(const bs_core *core);
/* Whether the top screen is an overlay (Menu, Exit confirm). */
bool bs_core_overlay_on_top(const bs_core *core);
/* Whether the content screen has a rail beside it: there is one and its ops
 * don't say no_rail (playback, the Error page, "Getting your library…"). */
bool bs_core_rail_present(const bs_core *core);
/* The keys overlay (Windows ticket 36): whether it is open, and input
 * from the pad or the mouse while it is (a click closes it, anything else
 * keeps it up). Does nothing while it is closed. */
bool bs_core_help_shown(const bs_core *core);
void bs_core_help_input(bs_core *core, bool close);
/* "Exit bigscreen?" was answered Yes: the model's quit_requested goes true. */
void bs_core_request_quit(bs_core *core);
/* Windows tickets 56 and 66: the playback screen has said what it does
 * with the press (bs_playback_note) and is about to do it: the first key's
 * line is logged now, if this press is that key, before a stop's slow part
 * (on Windows the display restore runs synchronously in it, about 0.9 s on
 * winbox). Otherwise the line is logged once the press is handled. */
void bs_core_first_key_now(bs_core *core);

/* A manual mark on a Movie (later an Episode) by outside id: writes
 * state.db at once (store/state.c) and notifies BS_CHANGE_WATCH, so ticks
 * and bars change everywhere. */
void bs_core_mark_watched(bs_core *core, const char *key, bool watched);
/* A manual mark on an Episode (an Episode row, or the Menu on one): marks
 * every Episode on the same file (a multi-episode file is marked as one),
 * counts as the Series' watch activity when marking watched, writes in one
 * transaction and notifies BS_CHANGE_WATCH. */
void bs_core_mark_episode_watched(bs_core *core, const char *key, bool watched);
/* A bulk mark (the Menu's Season and Series rows): every Episode with a file in
 * `season` of the Series (-1 = the whole Series), in one transaction of its own
 * (ADR 0009). Watching is the Series' watch activity; marking the whole Series
 * unwatched clears it. */
void bs_core_mark_episodes(bs_core *core, const char *series_key, int season, bool watched);
/* The Household chose a Follow State. */
void bs_core_set_follow(bs_core *core, const char *series_key, bs_follow_state follow);
/* A grid's sort and Unwatched filter. No screen reloads: the grid that changed
 * them does that itself. */
void bs_core_save_grid_prefs(bs_core *core, const char *grid, bs_grid_prefs prefs);
/* Wall-clock ms from the Clock port, for screens that show times relative
 * to now ("Airs 14 Nov", Missing vs not yet aired). */
int64_t bs_core_wall_ms(const bs_core *core);
/* The topmost screen that isn't an overlay (what's shown under the Menu),
 * or NULL. */
const struct bs_screen *bs_core_content_screen(const bs_core *core);
/* Play / Resume (from_start = false) or Play from start: hands over to the
 * Playback Controller (core/playback.h). */
void bs_core_play(bs_core *core, const bs_subject *subject, bool from_start);
/* What a data change touched, as a set of bits. A caller passes every bit that
 * may apply. A screen is reloaded only for the bits its ops list in reloads_on. */
typedef enum bs_change {
    BS_CHANGE_WATCH = 1 << 0,      /* state.db, by the Household or playback: Watch State, Resume
                                    * Points, Follow State, a Series' watch activity */
    BS_CHANGE_TITLES = 1 << 1,     /* a sync commit changed catalog.db: Titles, Episodes, files,
                                    * art, and the Arrivals recorded with them */
    BS_CHANGE_UNPLAYABLE = 1 << 2, /* an Unplayable mark was set or cleared */
    BS_CHANGE_NOTICES = 1 << 3,    /* the list of Notices */
    BS_CHANGE_CLOCK = 1 << 4,      /* only time passed: a screen's time-based rules reached the
                                    * boundary it gave (bs_screen_ops.next_change_ms; Codex KS01) */
} bs_change;

/* The catalog, state.db or the Notices changed (`changes`, bs_change bits).
 * Of the screens whose reloads_on meets them, the content screen and an
 * overlay over it reload at once (ticks, bars, buttons); every other one
 * reloads when it is next shown (ADR 0013). */
void bs_core_data_changed(bs_core *core, unsigned changes);
/* How many on_data_changed calls the core has made: the test knob for
 * which screens a data change reloads. */
uint64_t bs_core_reload_count(const bs_core *core);
/* Whether the on_data_changed being made is the deferred reload of a screen
 * that went stale while hidden (under another screen, or parked), made as it
 * is shown again (ADR 0013). Playback notifies its own Watch State change
 * before it pops its screen, so the page beneath gets exactly this reload,
 * after the pop. Home takes such a change as one that came while it was
 * hidden (ticket 17, CS-1); the Series page relies on seeing it with itself
 * on top (tickets 14 and 45). */
bool bs_core_change_while_hidden(const bs_core *core);
/* The Search Index (search_index.h), owned by the core: built at idle in
 * slices of BS_SEARCH_INDEX_SLICE_TITLES from bs_core_tick, never while a
 * film holds syncs, and rebuilt only after a BS_CHANGE_TITLES change. Until
 * a rebuild ends the previous index stays in use (ADR 0008's amendment on
 * slices).
 * bs_core_search_index never returns NULL: if no index is ready yet, what is
 * left of the first build is done now and logged (normally the core built it
 * at idle long before). The caller keeps the index alive with
 * bs_search_index_retain. */
bs_search_index *bs_core_search_index(bs_core *core);
/* The ready index, or NULL. For build_model, which may not change the core. */
bs_search_index *bs_core_search_index_ready(const bs_core *core);
/* How many indexes have been swapped in so far: the test knob. */
uint64_t bs_core_search_index_generation(const bs_core *core);
/* Refresh catalog (the Menu on Home, ticket 17): a full sweep of both
 * sources now, or as soon as the check each has in flight ends. */
void bs_core_refresh_catalog(bs_core *core);
/* Ids for asynchronous port requests (HTTP `start`, fs `probe_start`),
 * unique across cores (a late answer to a core closed by Try again never
 * matches the new one). */
uint64_t bs_core_next_request_id(bs_core *core);

/* Notices (core/notices.h). Raise by key with one sentence (printf-style);
 * the same key and sentence again changes nothing. Clear when the cause
 * clears. Dismiss hides it until its cause changes. */
void bs_core_notice_raise(bs_core *core, const char *key, const char *fmt, ...) BS_PRINTF(3, 4);
void bs_core_notice_clear(bs_core *core, const char *key);
void bs_core_notice_dismiss(bs_core *core, const char *key);
/* The active Notice's sentence (dismissed or not), or NULL. */
const char *bs_core_notice_sentence(const bs_core *core, const char *key);
/* The Error page's Try again was chosen: the model's retry_requested goes true. */
void bs_core_request_retry(bs_core *core);
/* The Notices, read-only (the Notices page lists them). */
const bs_notices *bs_core_notices(const bs_core *core);

/* The Playback Controller, for the playback screen. */
typedef struct bs_playback bs_playback;
bs_playback *bs_core_playback(const bs_core *core);

/* For the pad and the mouse (device_input.c, ticket 23): the top screen
 * (NULL when the stack is empty), the rail, the pad half of the Input
 * Mapper, and "rebuild the Screen Model". */
struct bs_screen;
struct bs_rail;
typedef struct bs_pad_mapper bs_pad_mapper;
struct bs_screen *bs_core_top_screen(bs_core *core);
struct bs_rail *bs_core_rail(bs_core *core);
bs_pad_mapper *bs_core_pad_mapper(bs_core *core);
void bs_core_model_changed(bs_core *core);
/* The mouse's edge scroll (Windows ticket 47, edge_scroll.h). */
struct bs_edge_scroll;
struct bs_edge_scroll *bs_core_edge_scroll(bs_core *core);

/* The mouse wheel's gesture (device_input.c, Windows ticket 46): what it
 * scrolls and where its last step left focus, so while the pointer stays
 * still the next notch carries on from there (rows slide under a still
 * pointer), and the fractions of a notch not yet stepped. */
typedef struct bs_wheel_gesture {
    bool on;
    bs_section_kind kind; /* the kind of section it scrolls (not the rail) */
    bs_screen_kind top;
    size_t depth;
    bool overlay, rail;
    int rail_entry;
    bs_focus focus;
    double rest_x, rest_y; /* notches owed, under one either way */
} bs_wheel_gesture;
bs_wheel_gesture *bs_core_wheel_gesture(bs_core *core);

#endif
