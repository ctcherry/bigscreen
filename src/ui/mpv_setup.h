/*
 * What the Player adapter (player_mpv.c) keeps from a fresh mpv's setup:
 * the names of the [mpv] options, which per-file settings then leave
 * alone, the log level it asks mpv for, and the gpu-hwdec-interop it
 * sets. Pure, so tests/ui/ can check them.
 *
 * A fresh mpv starts at the first Play and again after a handle is
 * abandoned or mpv quits by itself (MPV_EVENT_SHUTDOWN); each start sets
 * the names afresh, so the list doesn't grow per start (finding UL-16).
 */
#ifndef BS_MPV_SETUP_H
#define BS_MPV_SETUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/ports.h"

typedef struct bs_mpv_names {
    char **names;
    size_t count;
} bs_mpv_names;

/* Replaces the names with those of `options` (copied). */
void bs_mpv_names_set(bs_mpv_names *n, const bs_player_option *options, size_t count);
bool bs_mpv_names_has(const bs_mpv_names *n, const char *name);
void bs_mpv_names_free(bs_mpv_names *n);

/* The gpu-hwdec-interop a fresh mpv gets, from the hwdec it will use:
 * [mpv]'s hwdec when set, else the platform's (`platform_hwdec`).
 * vo=libmpv has no loading on demand, so with mpv's default (auto) its
 * render context loads every interop mpv was built with, hwdec=no
 * included: about 150-400 ms on the loop thread at the first Play
 * (ticket 226). So:
 *   - "vaapi" (Linux's zero-copy): "vaapi", the one interop it maps with;
 *   - a copy mode ("d3d11va-copy", "vaapi-copy", ...) or "no": "no", since
 *     a copy mode makes its own decode device and hands mpv frames in RAM;
 *   - anything else (auto, auto-safe, nvdec, a list): NULL, mpv's default,
 *     since a named interop blocks mpv loading any other.
 * NULL too when [mpv] sets gpu-hwdec-interop itself (applied later, it is
 * the one that counts). */
const char *bs_mpv_hwdec_interop(const char *platform_hwdec, const bs_player_option *options, size_t count);

/* The level for mpv_request_log_messages: "v" with debug logging on;
 * else "warn", the lowest the adapter's log keeps (an mpv `info` line
 * would only be read and dropped). */
const char *bs_mpv_log_request(bool debug);

#endif
