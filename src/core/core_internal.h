/*
 * What screens (src/core/screens/) may reach inside the core. Product rules
 * belong in Library Rules (core/library.h), which take the connection from
 * bs_core_library_db; screens never write SQL themselves.
 */
#ifndef BS_CORE_INTERNAL_H
#define BS_CORE_INTERNAL_H

#include <sqlite3.h>

#include "core/core.h"
#include "core/screen_model.h"
#include "core/screens/screen_kind.h"

/* catalog.db with state.db attached as "state". */
sqlite3 *bs_core_library_db(const bs_core *core);
const bs_config *bs_core_config(const bs_core *core);
const bs_ports *bs_core_ports(const bs_core *core);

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
/* The top screen's kind; the stack must not be empty. */
bs_screen_kind bs_core_top_kind(const bs_core *core);
/* Whether the top screen is an overlay (Menu, Exit confirm). */
bool bs_core_overlay_on_top(const bs_core *core);
/* "Exit bigscreen?" was answered Yes: the model's quit_requested goes true. */
void bs_core_request_quit(bs_core *core);

/* A manual mark on a Movie (later an Episode) by outside id: writes
 * state.db at once (store/state.c) and refreshes every screen, so ticks and
 * bars change everywhere. */
void bs_core_mark_watched(bs_core *core, const char *key, bool watched);
/* A manual mark on an Episode (an Episode row, or the Menu on one): marks
 * every Episode on the same file (a multi-episode file is marked as one),
 * counts as the Series' watch activity when marking watched, writes in one
 * transaction and refreshes every screen. */
void bs_core_mark_episode_watched(bs_core *core, const char *key, bool watched);
/* Wall-clock ms from the Clock port, for screens that show times relative
 * to now ("Airs 14 Nov", Missing vs not yet aired). */
int64_t bs_core_wall_ms(const bs_core *core);
/* The topmost screen that isn't an overlay (what's shown under the Menu),
 * or NULL. */
const struct bs_screen *bs_core_content_screen(const bs_core *core);
/* Play / Resume (from_start = false) or Play from start: hands over to the
 * Playback Controller (core/playback.h). */
void bs_core_play(bs_core *core, const bs_subject *subject, bool from_start);
/* The catalog or state.db changed: every screen reloads (ticks, bars,
 * buttons). */
void bs_core_data_changed(bs_core *core);
/* The Playback Controller, for the playback screen. */
typedef struct bs_playback bs_playback;
bs_playback *bs_core_playback(const bs_core *core);

#endif
