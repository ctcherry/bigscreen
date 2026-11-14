/*
 * The process's environment as a list, for the switches' start-up line
 * (switches.h; ADR 0012): environ_posix.c reads `environ`,
 * environ_win32.c GetEnvironmentStringsW, converted to UTF-8.
 */
#ifndef BS_PLATFORM_ENVIRON_OS_H
#define BS_PLATFORM_ENVIRON_OS_H

#include <stddef.h>

/* Copies of the "NAME=value" strings, *n of them (NULL and 0 if none).
 * Free with bs_environ_free. */
char **bs_environ_list(size_t *n);
void bs_environ_free(char **list, size_t n);

#endif
