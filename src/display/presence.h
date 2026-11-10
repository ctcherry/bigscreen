/*
 * Which Displays are there (ticket 18, Display loss on Windows): a
 * backend that is told "the Displays changed" rather than what changed
 * (Windows: SDL's display events, handed over by the loop) reads its
 * Displays again and diffs the names against the last read. Each name no
 * longer there is a Display gone, each new one a Display back, pushed into
 * the answer queue (display_os.h) for the drain to deliver.
 *
 * Names are the backend's own (the CCD friendly name on Windows, else the
 * device), compared exactly. Two Displays with the same name count as one:
 * it is gone only once neither is there.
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
