/*
 * What the Player adapter (player_mpv.c) keeps from a fresh mpv's setup:
 * the names of the [mpv] options, which per-file settings then leave
 * alone, and the log level it asks mpv for. Pure, so tests/ui/ can check
 * them.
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

/* The level for mpv_request_log_messages: "v" with debug logging on;
 * else "warn", the lowest the adapter's log keeps (an mpv `info` line
 * would only be read and dropped). */
const char *bs_mpv_log_request(bool debug);

/* mpv quit by itself (MPV_EVENT_SHUTDOWN; an [mpv] idle=no does it after
 * every file): the adapter lets that handle go, and the next Play starts a
 * fresh mpv. True when the core must also be told the file ended, because
 * it is still waiting on one (a load not yet started, or a file playing
 * whose END_FILE never came). */
bool bs_mpv_shutdown_ends_file(bool awaiting_start, int64_t current_entry);

#endif
