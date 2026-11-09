/*
 * The Error page: full screen, only when there is nothing to browse (a
 * blocking startup check failed, or this is the first launch and the config
 * needs setting up). Direction A: one plain sentence per problem, each
 * naming the file, key or rule and the fix, then Try again (focused) and
 * Quit. The core pushes it as its only screen when bs_core_open gets no
 * config (core.h).
 *
 * Try again sets the Screen Model's retry_requested (the platform loop then
 * re-runs startup from the top, reading the config again, and swaps in a
 * new core); Quit sets quit_requested. The page takes every Action itself,
 * so a bad [keys] section can't lock the Household out: Select presses the
 * focused button, directions move between the two, and Back quits (there is
 * nowhere else to go).
 */
#ifndef BS_SCREEN_ERROR_PAGE_H
#define BS_SCREEN_ERROR_PAGE_H

#include "core/startup.h"

typedef struct bs_error_page_params {
    const bs_check_report *report; /* the failures listed; copied; may be NULL */
} bs_error_page_params;

#endif
