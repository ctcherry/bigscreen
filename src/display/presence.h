/*
 * Which Displays are there (ticket 18, Display loss on Windows): a
 * backend that is told "the Displays changed" rather than what changed
 * (Windows: SDL's display events, handed over by the loop) reads its
 * Displays again and diffs their ids against the last read. Each id no
 * longer there is a Display gone, each new one a Display back, pushed into
 * the answer queue (display_os.h) for the drain to deliver.
 *
 * The ids are the backend's own (display_os.h: the device on Windows, so
 * two Displays with one friendly name stay two, Codex PX-3), compared
 * exactly. An id given twice counts once.
 *
 * Pure: no OS calls, so tests run it on every OS.
 */
#ifndef BS_DISPLAY_PRESENCE_H
#define BS_DISPLAY_PRESENCE_H

#include <stddef.h>

#include "display/display_os.h"

#define BS_DISPLAY_PRESENCE_MAX 16

typedef struct bs_display_presence {
    char names[BS_DISPLAY_PRESENCE_MAX][BS_DISPLAY_NAME_MAX];
    size_t count;
} bs_display_presence;

/* Replaces the set with `names` (count `n`; "" and past the cap are
 * skipped). With a queue, pushes GONE for each name that went, then BACK
 * for each that came, each in list order; with NULL (the first read) only
 * remembers them. Returns how many were pushed. */
size_t bs_display_presence_update(bs_display_presence *p, const char *const *names, size_t n,
                                  bs_display_answers *q);

#endif
