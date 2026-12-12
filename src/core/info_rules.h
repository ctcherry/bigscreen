/*
 * The Info Panel's rows: what the Player reports about the playing file
 * (bs_player_stats), with what the core knows of it (the frame rate, the
 * audio track playing), as label and value, e.g.
 *
 *   Video      HEVC · 3840×2160 · 23.976 fps · 18.2 Mb/s
 *   Decoder    vaapi · p010
 *   Colour     PQ · BT.2020
 *   Output     HDR10 · mastering 1000 cd/m² · MaxCLL 800
 *   Display    23.976 Hz · display-resample
 *   Frames     0 dropped · 0 dropped decoding · 2 mistimed
 *   A/V sync   +3 ms
 *   Audio      TrueHD Atmos 7.1 · English · 4.1 Mb/s
 *   Audio out  pipewire · 48000 Hz 7.1 (8 ch, floatp)
 *   Cache      42 s ahead · 310 MiB · 12.4 MB/s
 *
 * mpv's own names stay where they are what a log or a forum post would
 * use (vaapi, p010, display-resample). Anything unknown is left out, and
 * a row with nothing known is left out whole.
 *
 * Pure: the structs in, text out.
 */
#ifndef BS_INFO_RULES_H
#define BS_INFO_RULES_H

#include <stddef.h>

#include "core/ports.h"

#define BS_INFO_ROWS 10

typedef struct bs_info_row {
    char label[16];
    char value[160];
} bs_info_row;

typedef struct bs_info_extra {
    double content_fps;           /* the file's frame rate (LOADED); 0 = unknown */
    const bs_player_track *audio; /* the audio track playing; NULL = none or unknown */
} bs_info_extra;

/* Fills up to BS_INFO_ROWS rows, in the order above; returns how many. */
size_t bs_info_rows(const bs_player_stats *stats, const bs_info_extra *extra, bs_info_row out[BS_INFO_ROWS]);

#endif
