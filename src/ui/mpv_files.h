/*
 * Which mpv event belongs to which load (player_mpv.c; D-loop decision 5,
 * UL-7). Each loadfile the adapter sends is a file here, under the core's
 * load id (bs_player_load.id). mpv's loadfile reply gives the file's
 * playlist entry, and mpv queues that reply before the file's START_FILE
 * (the command completes on the core thread before the file starts), so
 * every START_FILE, END_FILE and first PLAYBACK_RESTART is matched to its
 * load by entry, not by counting. A file the core stopped, or replaced with
 * a later load, is "let go": its events reach the core no more, though its
 * END_FILE still ends its stop (mpv_stop.h). Counting START_FILEs instead
 * would break when a load is replaced before it starts: mpv then sends no
 * START_FILE for it.
 *
 * Pure (no mpv, no clock), so tests/ui/ drives it directly.
 */
#ifndef BS_UI_MPV_FILES_H
#define BS_UI_MPV_FILES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BS_MPV_FILES_MAX 8 /* files remembered on one handle; the oldest goes first */

typedef struct bs_mpv_file {
    uint64_t load_id; /* the port's id for the load (bs_player_load.id); never 0 */
    int64_t entry;    /* mpv's playlist_entry_id, from loadfile's reply; 0 = not known yet */
    bool replied;     /* loadfile's reply came, and accepted it */
    bool started;     /* its START_FILE was read */
    bool restarted;   /* its first PLAYBACK_RESTART was read */
    bool let_go;      /* stopped, or replaced by a later load: nothing more of it reaches the core */
} bs_mpv_file;

typedef struct bs_mpv_files {
    bs_mpv_file items[BS_MPV_FILES_MAX]; /* oldest first */
    size_t count;
    int64_t playing; /* the entry between its START_FILE and END_FILE in the queue read so far; 0 = none */
} bs_mpv_files;

/* A loadfile was sent for load_id: every older file is let go. */
void bs_mpv_files_loaded(bs_mpv_files *f, uint64_t load_id);
/* The core stops: the newest file is let go. Returns its load id, 0 if there was none to stop. */
uint64_t bs_mpv_files_stopped(bs_mpv_files *f);
/* loadfile's reply. ok: `entry` is its playlist entry. Refused: the file is forgotten, and the load id is
 * returned when the core must be told (it was not let go), else 0. */
uint64_t bs_mpv_files_load_reply(bs_mpv_files *f, uint64_t load_id, bool ok, int64_t entry);
/* START_FILE for `entry`. An entry no file has is taken as the oldest
 * accepted load's whose reply carried none (a libmpv older than client API
 * 1.102 gives no playlist_entry_id; not expected with libmpv 2.x). */
void bs_mpv_files_start(bs_mpv_files *f, int64_t entry);
/* END_FILE for `entry`: forgets the file. *ended = the load it was (0: not one of ours), for the stop
 * bookkeeping. Returns the load id to report the end to the core under, 0 = drop it. */
uint64_t bs_mpv_files_end(bs_mpv_files *f, int64_t entry, uint64_t *ended);
/* PLAYBACK_RESTART: the load id whose first frame this is, 0 = not a first frame the core waits for. */
uint64_t bs_mpv_files_first_frame(bs_mpv_files *f);
/* The load a property change read now belongs to: the file playing in mpv, if it is the newest and not
 * let go; else 0 (drop the event). */
uint64_t bs_mpv_files_current(const bs_mpv_files *f);
/* A file is loading or playing for the core (the newest, not let go): detach must stop it. */
bool bs_mpv_files_active(const bs_mpv_files *f);
/* That file's load id, 0 if none: the core still waits on it (mpv quitting by itself ends it). */
uint64_t bs_mpv_files_owed(const bs_mpv_files *f);
/* The handle is gone (abandoned or destroyed). */
void bs_mpv_files_reset(bs_mpv_files *f);
#endif
