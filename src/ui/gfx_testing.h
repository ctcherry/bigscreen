/*
 * For tests only (tests/ui/test_render_gl.c; Codex R4A-1, ticket 236): the
 * base pass's warm-up list and program cache seen from outside gfx.c, so a
 * test can run bs_gfx_prewarm to completion and then ask that every warmed
 * layer list is still there without a program being built again. Main
 * thread, with the GL context current, after bs_gfx_init.
 */
#ifndef BS_UI_GFX_TESTING_H
#define BS_UI_GFX_TESTING_H

#include <stdbool.h>

/* The warm-up list: its length, and its signatures through *sigs. */
int bs_gfx_prewarm_list(const char *const **sigs);
/* How many base programs have been built (linked, or loaded from a saved
 * binary) since bs_gfx_init, counting ones that didn't link. */
int bs_gfx_base_builds(void);
/* What drawing the layer list `sig` asks of the program cache: its program,
 * built if it isn't held (which bs_gfx_base_builds then counts). False if
 * `sig` isn't a layer list or its program doesn't link. */
bool bs_gfx_base_lookup(const char *sig);

#endif
