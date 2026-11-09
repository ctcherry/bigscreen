/*
 * What screens (src/core/screens/) may reach inside the core. Product rules
 * belong in Library Rules (core/library.h), which take the connection from
 * bs_core_library_db; screens never write SQL themselves.
 */
#ifndef BS_CORE_INTERNAL_H
#define BS_CORE_INTERNAL_H

#include <sqlite3.h>

#include "core/core.h"
#include "core/screens/screen_kind.h"

/* catalog.db with state.db attached as "state". */
sqlite3 *bs_core_library_db(const bs_core *core);
const bs_config *bs_core_config(const bs_core *core);
const bs_ports *bs_core_ports(const bs_core *core);

/* The screen stack, for the rail and the screens that sit above a section.
 * Pushing or popping marks the Screen Model dirty. */
void bs_core_push_screen(bs_core *core, bs_screen_kind kind, const void *params);
void bs_core_pop_screen(bs_core *core);
/* Pops everything and pushes `kind` as the new root (a section switch). */
void bs_core_replace_root(bs_core *core, bs_screen_kind kind);
size_t bs_core_screen_depth(const bs_core *core);
/* The top screen's kind; the stack must not be empty. */
bs_screen_kind bs_core_top_kind(const bs_core *core);
/* "Exit bigscreen?" was answered Yes: the model's quit_requested goes true. */
void bs_core_request_quit(bs_core *core);

#endif
