/*
 * "Getting your library…" (ticket 17): the first launch's screen, shown
 * instead of Home while the catalog has never been synced (no source has
 * ever answered, so there is nothing to draw Home from). The core replaces
 * it with Home once Movies and the Series list are in.
 *
 * Two variants, drawn like the Error page (near-black, one sentence):
 *   - waiting: "Getting your library…" and a quieter line under it. No
 *     buttons; Back asks "Exit bigscreen?".
 *   - failed (neither source answered): the Error page's variant
 *     (wayfinder 18). The lead sentence, each source's reason, "bigscreen
 *     tries again every 30 seconds.", then Try again (focused) and Quit,
 *     which behave as on the Error page (Try again re-runs startup from the
 *     top, reading the config again; Back quits). The core retries the
 *     syncs every 30 s meanwhile.
 *
 * Model: a ROW section of BS_CARD_TEXT items (the sentences), and in the
 * failed variant a BUTTONS section "Try again", "Quit".
 */
#ifndef BS_SCREEN_LIBRARY_WAIT_H
#define BS_SCREEN_LIBRARY_WAIT_H

#include <stddef.h>

#include "core/tunables.h"

struct bs_screen;

#define BS_LIBRARY_WAIT_SENTENCE "Getting your library…"
#define BS_LIBRARY_WAIT_DETAIL "Fetching Movies from Radarr and Series from Sonarr. Home opens as soon as they're in."
#define BS_LIBRARY_FAILED_SENTENCE "bigscreen can't get your library: neither Sonarr nor Radarr answered."
#define BS_LIBRARY_RETRY_SENTENCE "bigscreen tries again every " BS_STR(BS_FIRST_LAUNCH_RETRY_S) " seconds."

/* Switches `screen` (a library_wait screen) to the failed variant listing
 * `reasons` (copied; one per source), or back to waiting when count is 0. */
void bs_library_wait_set_failed(struct bs_screen *screen, const char *const *reasons, size_t count);

#endif
