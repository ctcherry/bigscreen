/*
 * What this build is, in one line: "bigscreen 0.1.0 (commit 5a3fe30,
 * built 2026-11-13, debug)": the version, the commit BUILD.txt states, the
 * day it was built (meson/build-commit.sh, ticket 58) and the Meson build
 * type (BT-1). `bigscreen --version` prints it, the first log line starts
 * with it, and the keys overlay shows it in its bottom corner (ticket 164),
 * all through this one function, so the three can never differ and a
 * stale install or a debug build shows wherever someone looks.
 *
 * Compiled-in constants only (src/core/meson.build): no OS call (ADR 8).
 */
#ifndef BS_CORE_BUILD_INFO_H
#define BS_CORE_BUILD_INFO_H

/* Static; never freed. */
const char *bs_build_line(void);

#endif
