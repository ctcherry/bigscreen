/*
 * The read-ahead cache's mpv options (ticket 30), from [playback]
 * cache_mb. Pure, so tests/ui/ can check the list the Player adapter
 * applies.
 *
 * Films play from a Media Share (a UNC path on Windows, a CIFS mount on
 * Linux). mpv's default, cache=auto, turns its big demuxer cache on only
 * for what it counts as a network stream; a file on a share is a local
 * file to it, so it reads about a second ahead and a slow moment on the
 * share stalls the picture. With cache_mb > 0 the cache is always on:
 * cache_mb MiB ahead, a modest amount kept behind for seeking back, no
 * time limit that caps the read-ahead first, and a pause to refill when
 * it runs dry. 0 leaves mpv's own choice (cache=auto).
 */
#ifndef BS_MPV_CACHE_H
#define BS_MPV_CACHE_H

#include <stddef.h>

#include "core/ports.h"

#define BS_MPV_CACHE_BACK_MIB 50 /* kept behind for seeking back (mpv's default) */
/* High enough that the byte limit always comes first: 4096 MiB (the most
 * cache_mb allows) lasts 9 hours at 1 Mbit/s. */
#define BS_MPV_CACHE_SECS 86400
#define BS_MPV_CACHE_MAX_OPTIONS 5

typedef struct bs_mpv_cache {
    bs_player_option options[BS_MPV_CACHE_MAX_OPTIONS]; /* in order; values may point into the bufs */
    size_t count;
    char max_bytes[24];
    char back_bytes[24];
    char secs[24];
} bs_mpv_cache;

/* Fills *out for cache_mb (0 = cache=auto alone). *out must stay where it
 * is while the options are used. */
void bs_mpv_cache_options(int cache_mb, bs_mpv_cache *out);

#endif
