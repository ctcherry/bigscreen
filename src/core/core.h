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
/* Opens the core for what startup found: the real core when the blocking
 * checks passed (and its stores opened), else one in error mode listing the
 * failures. Never NULL. `startup` (and its config) must outlive the core.
 * The CLI uses this at launch and again for Try again. */
bs_core *bs_core_open_for_startup(const bs_startup *startup, const bs_ports *ports, const bs_dirs *dirs,
                                  bool run_background_checks);
void bs_core_close(bs_core *core);

/* An Action from the Input Mapper (see action.h). */
void bs_core_on_action(bs_core *core, const bs_action_event *event);

/* A raw key edge from a keyboard or remote (OS repeat excluded): the Input
 * Mapper turns it into Actions, with repeat and long-press on the core's
 * deadlines. Time is the Clock port's. */
void bs_core_on_key(bs_core *core, const bs_raw_key *key);
/* A held button from a source that has no key name (the pad, ticket 23):
 * PRESS now, REPEAT while held, RELEASE on up. `source` identifies the
 * button ("pad0:dpad_up"). Not for pad A, which sends a PRESS Action. */
void bs_core_on_held_action(bs_core *core, const char *source, bs_action action, bool down);

/* Typed text (UTF-8) from a physical keyboard, while the model's
 * `wants_text` is set; otherwise ignored. */
void bs_core_on_text(bs_core *core, const char *utf8);

/* Answers from asynchronous ports, delivered on the core's thread. */
void bs_core_on_player_event(bs_core *core, const bs_player_event *event);
void bs_core_on_display_result(bs_core *core, bool applied);
/* The answer to an HTTP port `start` with this id. The core reads it (and
 * may take its body, leaving NULL); the caller clears it afterwards. */
void bs_core_on_http_response(bs_core *core, uint64_t id, bs_http_response *response);
/* The answer to an fs port `probe_start` with this id: 0 or an errno value
 * (ticket 20). */
void bs_core_on_fs_result(bs_core *core, uint64_t id, int err);

/* The read-only Screen Model (see screen_model.h), rebuilt if anything
 * changed. Valid until the next call into the core. */
const bs_screen_model *bs_core_model(bs_core *core);

/* Clock-port monotonic ms of the next timer or animation deadline, or -1
 * for none. Opening the core schedules the startup light sync for "now",
 * so the first tick runs it. */
int64_t bs_core_next_deadline_ms(const bs_core *core);
/* Runs whatever is due at the Clock port's current time. */
void bs_core_tick(bs_core *core);

#endif
