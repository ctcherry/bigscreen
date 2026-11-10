/*
 * A shared library opened at run time instead of at load time (ADR 0012:
 * one file per OS, dynlib_posix.c and dynlib_win32.c). libmpv is opened
 * this way on the first Play (mpv_lazy.c), so a launch doesn't load it and
 * the ~200 libraries behind it (O14).
 */
#ifndef BS_UI_DYNLIB_H
#define BS_UI_DYNLIB_H

#include <stddef.h>

typedef void (*bs_dynlib_fn)(void);

/* libmpv's file name on this OS, as the loader looks it up. */
extern const char bs_dynlib_mpv_name[];

/* Opens the library by name, searched as at load time; NULL with a reason
 * in `why` when it can't be. Never closed. */
void *bs_dynlib_open(const char *name, char *why, size_t why_size);
/* A function of it, or NULL. */
bs_dynlib_fn bs_dynlib_sym(void *lib, const char *name);

#endif
