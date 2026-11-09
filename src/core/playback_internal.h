/*
 * The Playback Controller's insides, shared by its files:
 *   playback.c     starting, Watch State saves, stopping (ticket 09)
 * and, as they land, one file per concern, e.g.
 *   playback_switch.c   display mode switch and hold (ticket 10)
 *   playback_overlay.c  Playback Overlay, seeking, burn-in (ticket 12)
 * Each ticket keeps its fields in its own block of struct bs_playback and
 * its logic in its own file, calling the shared helpers below.
 */
#ifndef BS_PLAYBACK_INTERNAL_H
#define BS_PLAYBACK_INTERNAL_H

#include "core/playback.h"

/* Resume Points are saved this often while playing (spec: "about every
 * 10 s"). */
#define SAVE_INTERVAL_MS 10000

struct bs_playback {
    /* -- starting, Watch State, stopping (ticket 09) -- */
    bool active; /* a session: the playback screen is on the stack */
    bs_playback_phase phase;
    char *key;
    char *title;
    char *message;
    bool player_loaded; /* the Player holds our file: stop it at the end */
    bool art_paused;    /* we asked the Artwork port to hold downloads */
    bool loaded;        /* BS_PLAYER_LOADED arrived */
    bool played;        /* time-pos moved while playing: there is something to save */
    bool watched;       /* marked Watched during this session */
    int64_t position_ms; /* -1 = unknown */
    int64_t duration_ms; /* -1 = unknown */
    double percent;      /* -1 = unknown */
    int64_t save_due_ms; /* monotonic; -1 = none */

    /* -- display mode switch and hold (ticket 10) -- */

    /* -- Playback Overlay, seeking, burn-in (ticket 12) -- */
};

int64_t bs_pb_monotonic_now(const bs_core *core);
/* Saves the Resume Point (or Watched) by core/watch_rules.h's rules. */
void bs_pb_save(bs_core *core, bs_playback *p, const char *why);
/* Shows a one-sentence start failure (takes `message`). */
void bs_pb_show_failure(bs_core *core, bs_playback *p, char *message);
/* The first frame is ready and nothing holds the start: unpause and start
 * the periodic saves. */
void bs_pb_begin_playing(bs_core *core, bs_playback *p);
void bs_pb_start_saving(bs_core *core, bs_playback *p);
/* Mirrors a pause or resume into the session (saves on pause). */
void bs_pb_set_paused(bs_core *core, bs_playback *p, bool paused);
/* Ends the session: save, stop the Player, release the art, pop the screen. */
void bs_pb_finish(bs_core *core, bs_playback *p, bool stop_player, bool pop, const char *why);
/* The earlier of two monotonic deadlines, where -1 means none. */
int64_t bs_pb_min_deadline(int64_t a, int64_t b);

#endif
