/*
 * POSIX-only extras of the CLI test seam, for tests that only build there
 * (the Supervisor's): a cli_spawn process's pid, and any signal by number.
 * Implemented in cli_harness_os_posix.c.
 */
#ifndef BS_CLI_HARNESS_POSIX_H
#define BS_CLI_HARNESS_POSIX_H

#include <sys/types.h>

#include "cli_harness.h"

pid_t cli_proc_pid(const cli_proc *p);
void cli_proc_signal(cli_proc *p, int sig);

#endif
