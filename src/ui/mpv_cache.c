/* The read-ahead cache's mpv options; see mpv_cache.h. */
#include "ui/mpv_cache.h"

#include <stdio.h>

static void add(bs_mpv_cache *c, const char *name, const char *value)
{
    c->options[c->count++] = (bs_player_option){.name = name, .value = value};
}

void bs_mpv_cache_options(int cache_mb, bs_mpv_cache *out)
{
    *out = (bs_mpv_cache){0};
    if (cache_mb <= 0) {
        add(out, "cache", "auto");
        return;
    }
    snprintf(out->max_bytes, sizeof out->max_bytes, "%dMiB", cache_mb);
    snprintf(out->back_bytes, sizeof out->back_bytes, "%dMiB", BS_MPV_CACHE_BACK_MIB);
    snprintf(out->secs, sizeof out->secs, "%d", BS_MPV_CACHE_SECS);
    add(out, "cache", "yes");
    add(out, "demuxer-max-bytes", out->max_bytes);
    add(out, "demuxer-max-back-bytes", out->back_bytes);
    add(out, "cache-secs", out->secs);
    add(out, "cache-pause", "yes");
}
