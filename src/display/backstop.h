/*
 * The next-start backstop (ADR 0006, ADR 0011): puts back the mode a
 * leftover display-mode marker names. Shared by every OS, over the backend
 * in display_os.h. Used by the Supervisor after the app exits, and by the
 * app at startup and at exit (src/platform/display_port.c).
 */
#ifndef BS_DISPLAY_BACKSTOP_H
#define BS_DISPLAY_BACKSTOP_H

#include <stddef.h>

#include "display/display_os.h"

typedef enum bs_display_restore {
    BS_DISPLAY_RESTORE_NONE,     /* no marker */
    BS_DISPLAY_RESTORE_DONE,     /* applied; the marker is gone */
    BS_DISPLAY_RESTORE_ALREADY,  /* the Display already had that mode; the marker is gone */
    BS_DISPLAY_RESTORE_INVALID,  /* the marker was unreadable; it is gone */
    BS_DISPLAY_RESTORE_FAILED,   /* refused, timed out, or no such mode or Display; the marker stays */
} bs_display_restore;

/* Waits up to timeout_ms for the answer to request `id`, pumping `os`, and
 * takes it from `answers`. 1 applied, 0 failed, -1 timed out or lost. */
int bs_display_wait_answer(bs_display_os *os, bs_display_answers *answers, uint32_t id, int timeout_ms,
                           bs_display_answer *out);

/* Puts back the mode a leftover marker at `path` names and waits up to
 * timeout_ms for the answer (blocking; the answer takes about 10 ms on
 * KWin). `os` may be NULL (nothing to talk to), and then a marker stays.
 * Writes a one-line account to `detail` for the log. */
bs_display_restore bs_display_restore_marker(bs_display_os *os, bs_display_answers *answers, const char *path,
                                             int timeout_ms, char *detail, size_t detail_size);
/* The same after a switch that got no answer (Settle, Codex PX-5): the mode
 * the Display reports is only the last one heard of, and the switch may
 * still apply. So when it reports the marker's mode, the marker stays
 * (BS_DISPLAY_RESTORE_FAILED) for the Supervisor or the next start, whose
 * new connection reads the mode again. */
bs_display_restore bs_display_restore_marker_unsure(bs_display_os *os, bs_display_answers *answers, const char *path,
                                                    int timeout_ms, char *detail, size_t detail_size);

#endif
