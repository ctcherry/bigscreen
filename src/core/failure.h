/*
 * Playback failure reasons (spec module 12 → Failures; wayfinder 18's
 * reason table): pure classification of an errno from the start check or
 * of the Player's end-file error, and the one sentence each reason shows
 * in the Playback message, on the page's reason line and in the log.
 *
 *   Media Share unavailable  the share root can't be reached (never marks)
 *   Not on the share         ENOENT / ENOTDIR, share root reachable
 *   Permission denied        EACCES / EPERM
 *   Read error               EIO and every other errno
 *   Not a video              mpv: unrecognised format, no video or audio
 *   Can't decode             mpv: no decoder for the codec, or decoding
 *                            fails at the start
 *   Damaged                  mpv: demuxer or packet errors
 *   Unknown                  anything else
 *
 * A reason caused by the file itself sets the Unplayable mark
 * (bs_failure_marks_at_start); a failure partway through sets it only for
 * Damaged and Can't decode (bs_failure_marks_mid_play).
 */
#ifndef BS_FAILURE_H
#define BS_FAILURE_H

#include <stdbool.h>


typedef enum bs_failure {
    BS_FAILURE_NONE,
    BS_FAILURE_SHARE_UNAVAILABLE,
    BS_FAILURE_NOT_FOUND,
    BS_FAILURE_PERMISSION,
    BS_FAILURE_READ_ERROR,
    BS_FAILURE_NOT_VIDEO,
    BS_FAILURE_CANT_DECODE,
    BS_FAILURE_DAMAGED,
    BS_FAILURE_UNKNOWN,
} bs_failure;

/* A failed open/read check (err != 0). `share_reachable`: the path-map
 * rule's `to` folder answers and isn't an empty mount point. */
bs_failure bs_failure_from_errno(int err, bool share_reachable);

/* The Player's end-file error (`error`: mpv's error string; `detail`: the
 * last error-level line mpv logged in the final seconds before the end,
 * ui/mpv_last_error.h; either may be NULL). *codec gets the
 * codec named in a decoder failure (malloc'd) or NULL. */
bs_failure bs_failure_from_player(const char *error, const char *detail, char **codec);

/* The reason's sentence (malloc'd). `arg` fills it where the table has a
 * blank: the share root for Media Share unavailable, the codec for Can't
 * decode (may be NULL). `source` ("Radarr", "Sonarr") for Not on the share. */
char *bs_failure_sentence(bs_failure reason, const char *arg, const char *source);

/* The stable id stored in catalog.db ("not_found", ...), and back
 * (BS_FAILURE_NONE for an unknown id). */
const char *bs_failure_id(bs_failure reason);
bs_failure bs_failure_from_id(const char *id);

bool bs_failure_marks_at_start(bs_failure reason);
bool bs_failure_marks_mid_play(bs_failure reason);

#endif
