/*
 * Media Facts: what a Movie's or an Episode's file is, as Radarr and Sonarr
 * measured it (their mediaInfo, kept in the catalog's raw JSON) and the
 * file's size. The pages show them before Play:
 *
 *   badges   "4K", "HDR10", "TrueHD Atmos 7.1": the picture and the sound
 *            at a glance
 *   details  "HEVC 10-bit · 20 audio tracks · 27 subtitles · 63 GB ·
 *            62 Mb/s": the rest, quieter
 *   short    "4K · HDR10 · Atmos": one Episode row's
 *
 * Only the first audio track's codec and channels are known (that is what
 * the services report); the track counts are every track. The bitrate is
 * the file's average, its size over its running time, since the services'
 * own bitrate is 0 for most files. Anything unknown is left out, so a file
 * with no mediaInfo shows only its size, and no file shows nothing.
 *
 * Pure: the struct in, text out. The library fills the struct
 * (bs_library_movie_media, and each Episode's with its list).
 */
#ifndef BS_MEDIA_FACTS_H
#define BS_MEDIA_FACTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct bs_media_facts {
    bool measured;      /* there was a mediaInfo; false leaves only `size` */
    int width, height;  /* 0 = unknown */
    char *range;        /* videoDynamicRangeType: "", "HDR10", "DV HDR10", ...; NULL = unknown */
    char *video_codec;  /* "x265", "h264", "AVC", ...; NULL = unknown */
    int bit_depth;      /* 0 = unknown */
    char *audio_codec;  /* the first audio track's: "TrueHD Atmos", "EAC3", ...; NULL = unknown */
    double channels;    /* the first audio track's: 7.1, 5.1, 2, 1; 0 = unknown */
    int audio_tracks;   /* 0 = unknown */
    int subtitle_tracks;
    int64_t size;       /* bytes; 0 = unknown */
    int runtime_s;      /* the file's own running time; 0 = unknown */
} bs_media_facts;

void bs_media_facts_clear(bs_media_facts *f);

#define BS_MEDIA_BADGES 3
#define BS_MEDIA_BADGE_SIZE 48

/* Up to BS_MEDIA_BADGES badges, in order: resolution, dynamic range (none
 * for SDR), audio. Returns how many. */
int bs_media_badges(const bs_media_facts *f, char out[BS_MEDIA_BADGES][BS_MEDIA_BADGE_SIZE]);
/* The details line, "" if nothing is known. */
void bs_media_details(const bs_media_facts *f, char *buf, size_t size);
/* An Episode row's line, "" if nothing is known. */
void bs_media_short(const bs_media_facts *f, char *buf, size_t size);

/* "1920x1080" → 1920, 1080; false (zeros) for anything else. */
bool bs_media_parse_resolution(const char *text, int *width, int *height);
/* mediaInfo.runTime: "2:16:18", "46:35"; 0 for anything else. */
int bs_media_parse_runtime(const char *text);
/* "eng/ger/jpn" → 3, "" or NULL → 0. */
int bs_media_count_list(const char *text);

#endif
