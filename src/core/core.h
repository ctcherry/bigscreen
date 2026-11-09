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

#include "core/config.h"
#include "core/diag.h"
#include "core/paths.h"
#include "core/ports.h"

typedef struct bs_core bs_core;

typedef struct bs_core_init {
    const bs_config *config; /* must outlive the core */
    const bs_ports *ports;   /* must outlive the core */
    const bs_dirs *dirs;
} bs_core_init;

/* Opens catalog.db (cache dir) and state.db (data dir), creating the dirs
 * and applying migrations. Returns NULL and adds an error to `diags` on
 * failure. */
bs_core *bs_core_open(const bs_core_init *init, bs_diags *diags);
void bs_core_close(bs_core *core);

/* Answers from asynchronous ports, delivered on the core's thread. */
void bs_core_on_player_event(bs_core *core, const bs_player_event *event);
void bs_core_on_display_result(bs_core *core, bool applied);

/* Monotonic ms of the next timer or animation deadline, or -1 for none. */
int64_t bs_core_next_deadline_ms(const bs_core *core);
/* Runs whatever is due at the Clock port's current time. */
void bs_core_tick(bs_core *core);

#endif
