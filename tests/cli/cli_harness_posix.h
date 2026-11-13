/*
 * POSIX-only extras of the CLI test seam, for tests that only build there
 * (the Supervisor's): a cli_spawn process's pid, any signal by number, and
 * a hook that sets up the child just before it execs.
 * Implemented in cli_harness_os_posix.c.
 */
#ifndef BS_CLI_HARNESS_POSIX_H
#define BS_CLI_HARNESS_POSIX_H

#include <sys/types.h>

#include "cli_harness.h"

pid_t cli_proc_pid(const cli_proc *p);
void cli_proc_signal(cli_proc *p, int sig);
/* Runs `setup` in each cli_spawn child after its stdin, stdout and stderr
 * are in place and before it execs (async-signal-safe calls only), for
 * what a launcher can leave behind: an ignored signal, a dead stderr.
 * NULL turns it off. */
void cli_set_child_setup(void (*setup)(void));

#endif
