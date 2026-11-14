/*
 * Windows-only extras of the CLI test seam, for tests that only build
 * there: a cli_spawn process's id, and a message sent to its windows as
 * Windows itself would send it. Implemented in cli_harness_os_win32.c.
 */
#ifndef BS_CLI_HARNESS_WIN32_H
#define BS_CLI_HARNESS_WIN32_H

#include <stdbool.h>
#include <stdint.h>

#include "cli_harness.h"

unsigned long cli_proc_pid(const cli_proc *p);
/* Waits until its first thread (an SDL app's loop thread) has used no CPU
 * for quiet_ms, as one asleep in its wait: true then, false if timeout_ms
 * passed first or its times can't be read. */
bool cli_proc_wait_quiet(cli_proc *p, int quiet_ms, int timeout_ms);
/* Sends msg (wparam, lparam) to each of its top-level windows in turn with
 * SendMessageTimeoutW, as Windows sends WM_QUERYENDSESSION and
 * WM_ENDSESSION at log off: it returns once each has answered, or has
 * gone, or timeout_ms passed. False if no window answered. *result (may be
 * NULL) is 1 if every answer was nonzero, as Windows reads
 * WM_QUERYENDSESSION, else 0. The process's other windows (SDL's helper,
 * the IME's) answer too, and may go once the app quits. */
bool cli_proc_send(cli_proc *p, unsigned msg, uintptr_t wparam, intptr_t lparam, int timeout_ms,
                   intptr_t *result);

#endif
