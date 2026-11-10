/*
 * The few OS calls the core test harness makes (ADR 0012 shape): a temp
 * tree, file modes, and the real filesystem the fake fs wraps.
 * harness_os_posix.c and harness_os_win32.c implement them; Meson picks one.
 */
#ifndef BS_TEST_HARNESS_OS_H
#define BS_TEST_HARNESS_OS_H

#include <stdbool.h>

#include "core/ports.h"

/* Makes a new, empty temp directory and returns its path (caller frees).
 * Exits 99 on failure. */
char *harness_os_temp_root(void);
/* Deletes a tree made under harness_os_temp_root. */
void harness_os_remove_tree(const char *root);
/* Gives a file Unix permission bits (POSIX only; a no-op on Windows).
 * False on failure. */
bool harness_os_set_mode(const char *path, unsigned mode);
/* The real filesystem port, wrapped by fake_fs. */
const bs_fs_port *harness_os_real_fs(void);

#endif
