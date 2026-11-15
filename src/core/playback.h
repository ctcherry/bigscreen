/*
 * The Playback Controller (spec module 12), part of the core, over the
 * Player port. Starting, Resume and Watch State (ticket 09, playback.c); the
 * display mode switch and hold (ticket 10, playback_switch.c); the Playback
 * Overlay, seeking and burn-in (ticket 12, playback_overlay.c; see
 * bs_playback_on_input); tracks (ticket 13, playback_tracks.c); Episodes and
 * Auto-play (ticket 14, playback_autoplay.c); failures and the hung-share
 * watchdog (ticket 21, playback_failures.c); and Display loss (Windows
 * ticket 17, playback_loss.c). Each is described below.
 *
 * Starting: Play on a Movie page (bs_core_play) looks up the Movie's file,
 * rewrites its path through Path Mapping, checks it opens through the fs
 * port, loads it paused 5 s before the Resume Point (0 for Play from
 * start), holds the Artwork downloads, and pushes the playback screen
 * (screens/playback.c) over the page. When the Player says the first frame
 * is ready (BS_PLAYER_LOADED) it unpauses. A start that fails (no path
 * mapping, the file doesn't open, the Player can't play it) leaves Watch
 * State untouched and shows a one-sentence message on the playback screen
 * until Back or OK returns to the page, or 30 min pass with no input (the
 * sentence then stays as a Notice). (Ticket 21 classifies the reasons.)
 *
 * Watch State, from the Player's time-pos / duration / percent-pos: the
 * Resume Point is saved about every 10 s (a Clock deadline) while playing,
 * and on pause and stop, by core/watch_rules.h's rules. Passing the
 * watched threshold marks the Movie Watched (clearing the Resume Point);
 * after that, saves keep it cleared while the position stays past the
 * threshold, and save it again once a seek has brought it back below. The
 * end of the file marks it Watched too, whatever the threshold saw; an end
 * of file well short of the duration with nothing logged (the stream
 * stopped) never does: it keeps the Resume Point and returns to the page.
 * Nothing is saved before playback actually ran.
 *
 * Display mode switch and hold (playback_switch.c, ticket 10): when the
 * first frame is ready, a content frame rate the display doesn't match
 * (core/display_rules.h) switches the display through the Display port and
 * holds, paused, on the hold screen (BS_PLAYBACK_HOLD) until the TV/AVR has
 * re-locked: the config's delay for that direction, timed from applied().
 * Then display-fps-override is set to the new rate and audio and video
 * start together. With no switch it is set to the current rate and playback
 * starts at once; failed() plays at the current rate. A rate the Display
 * port refuses (no such mode) is followed by the next that also plays the
 * content evenly (50 Hz for 25 fps), else the current rate. No answer in
 * BS_DISPLAY_ANSWER_TIMEOUT_MS: the request is forgotten and playback
 * starts at the current rate. The end of the session puts the original
 * mode back; Back during the hold stops and restores. Entering a hold from
 * playing or paused lets go of a held seek key and Shift.
 *
 * Early switch: when the catalog has the file's frame rate (Radarr's or
 * Sonarr's mediaInfo.videoFps), the switch is asked as the file is loaded,
 * before the first frame, so the TV re-locks while mpv opens and decodes.
 * The first frame then holds for the answer and what is left of the
 * delay. If mpv's rate disagrees, it switches again (or puts the original
 * mode back) and holds for that, ending where switching at the first
 * frame would have. With no catalog rate nothing changes.
 *
 * Stopping (Back, the stop Action, the end of the file, the core closing):
 * save, stop the Player, release the Artwork downloads, pop the playback
 * screen so focus is back on the page's button, and refresh every screen.
 * Back and stop while it plays or is paused ask first (ticket 68, "Stop
 * watching?"); the end of the file, Auto-play, a failure and closing
 * don't.
 *
 * Episodes and Auto-play (playback_autoplay.c, ticket 14): an Episode's
 * file comes from Library Rules (bs_library_episode_file) through Sonarr's
 * Path Mapping; a multi-episode file plays once and its Resume Point and
 * Watched go to every Episode on it. Near the end the Next Episode prompt
 * counts down to Auto-play of the next regular Episode in the Season (at a
 * credits chapter, 10 s; without one, to the end of the file); at a
 * Season's end, a missing next Episode or after "Still watching?" many
 * Auto-plays it stops on an end screen (BS_PLAYBACK_END) instead, which
 * ends the session after 30 min with no input. Between
 * Auto-played Episodes the playback screen stays, and the display keeps
 * its rate; the original mode comes back when the session ends.
 *
 * The core owns one bs_playback and routes to it (core.c); the playback
 * screen reaches it with bs_core_playback (core_internal.h).
 */
#ifndef BS_PLAYBACK_H
#define BS_PLAYBACK_H

#include <stdbool.h>
#include <stdint.h>

#include "core/action.h"
#include "core/ports.h"
#include "core/screen_model.h"
#include "core/track_rules.h"

typedef struct bs_core bs_core;
typedef struct bs_playback bs_playback;

bs_playback *bs_playback_new(void);
/* Ends a session still running (saving its Resume Point), then frees. */
void bs_playback_free(bs_core *core, bs_playback *p);

/* Play / Resume (from_start = false) or Play from start. Does nothing while
 * a session runs. */
void bs_playback_play(bs_core *core, bs_playback *p, const bs_subject *subject, bool from_start);
/* A Player event; true when the Screen Model changed. */
bool bs_playback_on_player_event(bs_core *core, bs_playback *p, const bs_player_event *event);
/* Clock monotonic ms of the earliest playback deadline (a Resume Point save,
 * the hold, overlay and burn-in timers, the Next Episode countdown, the
 * watchdog, a message or end screen, Display loss, not presenting), or -1. */
int64_t bs_playback_next_deadline_ms(const bs_playback *p);
/* Runs what is due at `now_ms`; true when the Screen Model changed. */
bool bs_playback_tick(bs_core *core, bs_playback *p, int64_t now_ms);

/* An answer to an fs probe_start (bs_core_on_fs_result): true when it was
 * Play's start check (ticket 21, playback_failures.c), which may change
 * the Screen Model. */
bool bs_playback_on_fs_result(bs_core *core, bs_playback *p, uint64_t id, const bs_fs_probe_result *result);

/* The Display Mode Switcher's answer (bs_core_on_display_result); true
 * when the Screen Model changed. (playback_switch.c, ticket 10) */
bool bs_playback_on_display_result(bs_core *core, bs_playback *p, bool applied);

/* Display loss (playback_loss.c, ticket 17; spec module 14). The Display
 * port reports the Display gone and back, by name.
 *   - A removal during a switch or restore in flight or its Settle hold is
 *     ignored (TVs and AVRs blip hotplug while re-locking); if the Display
 *     is still absent once they are over, the grace starts then, and a
 *     grace already running when an answer starts Settle waits for it
 *     again. Elsewhere the
 *     Display counts as gone only after BS_DISPLAY_LOSS_GRACE_MS absent. If
 *     it comes back sooner but no longer at the switched mode, a playing
 *     film is paused, the switch is asked again and playback holds for
 *     the answer and Settle; then it stays paused until Play (ticket 260).
 *   - On loss: playback pauses (saving the Resume Point), a request in
 *     flight or a hold is cancelled (a late answer is ignored), the switch
 *     ends without a restore against the missing Display, the marker stays,
 *     and the window counts as hidden. Away from playback only the window
 *     hides.
 *   - On return: the Display port's backstop runs against the marker
 *     (restore, or delete it if already at that mode); the window draws
 *     again; playback stays paused with the Playback Overlay.
 *   - Play after that, with nothing switched, runs the play-start switch
 *     for the current Title, with its Settle hold.
 * True when the Screen Model changed. */
bool bs_playback_on_display_gone(bs_core *core, bs_playback *p, const char *name);
bool bs_playback_on_display_back(bs_core *core, bs_playback *p, const char *name);
/* The mode changed under us (playback_loss.c, ticket 241): the Display
 * stayed, but its mode changed with no request of ours in flight.
 *   - Only while a switch of ours is in force and a file is playing, paused
 *     or held; otherwise nothing is done.
 *   - During a request or its Settle the check waits until Settle is over.
 *   - At the mode we asked for, nothing; otherwise the switch is asked again
 *     with the re-switch hold of a Display back at another mode (a playing
 *     film paused before asking; after the answer and Settle it stays
 *     paused until Play, ticket 260). A first start's hold isn't paused and
 *     starts as usual. An ask that fails leaves it paused, with no hold.
 *   - At most BS_DISPLAY_MODE_RESWITCH_MAX asks per file, failed ones
 *     included: past that the mode stays as the system set it, and mpv is
 *     told its rate.
 * True when the Screen Model changed. */
bool bs_playback_on_display_mode_changed(bs_core *core, bs_playback *p, const char *name,
                                         const bs_display_mode *mode);
/* The Display is lost: the window counts as hidden. */
bool bs_playback_display_lost(const bs_playback *p);

/* Not presenting (playback_presenting.c, UL-3): the loop can show nothing
 * (a stall, a hidden or minimised window, a display that is off).
 *   - After BS_NOT_PRESENTING_GRACE_MS of it a playing film pauses, as an
 *     ordinary pause (the Resume Point saved, the overlay up, a Next
 *     Episode countdown held). No grace runs during a switch or a restore
 *     in flight or its Settle; it starts once they are over.
 *   - A file about to start while it lasts past the grace comes up paused
 *     at its first frame; an auto-started Episode inside the grace waits
 *     in the hold for presenting (then starts) or the grace (then comes up
 *     paused). A file started by hand inside the grace plays.
 *   - Presenting counts as back once it has lasted BS_PRESENTING_AGAIN_MS.
 *     Nothing resumes by itself; a session it paused shows the overlay
 *     undimmed. Play while still not presenting plays, and isn't paused
 *     again until presenting has come back and stopped again.
 *   - Independent of Display loss: it never hides the window or ends the
 *     switch.
 * True when the Screen Model changed. */
bool bs_playback_on_not_presenting(bs_core *core, bs_playback *p, const char *why);
bool bs_playback_on_presenting(bs_core *core, bs_playback *p);

/* For the playback screen. */
bool bs_playback_active(const bs_playback *p);
/* A film is starting, in the hold or playing: Catalog Sync starts no light
 * sync or full sweep now (sync_runner.h). Paused, an end screen or a
 * message don't hold. */
bool bs_playback_holds_sync(const bs_playback *p);
/* The catalog's Titles changed (a sync committed, which a pause doesn't
 * hold). An Episode that got its tvdbId since the session started has had
 * its Watch State moved to its new key in that commit: the session's keys
 * (the Episode, every Episode on the file, Auto-play's next one) move with
 * it, so later saves and the Watched mark land on the new key (Codex
 * KD-02). */
void bs_playback_on_titles_changed(bs_core *core, bs_playback *p);
/* Windows ticket 56: the first key of each session is logged at debug
 * with what took it. bs_playback_first_key is true once per session, for
 * its first key down, with the session's state then in `state`, and
 * bs_playback_first_key_again hands the line to the next key down (ticket
 * 66: that key didn't map to an Action, so the session is unchanged);
 * bs_playback_note records what the playback screen does with a press
 * ("stopped", "hid the overlay"), before it does it, and logs the first
 * key's line then (bs_core_first_key_now, ticket 66: not after a stop's
 * synchronous display restore); bs_playback_input_note reads it back
 * (NULL: nothing said since). */
bool bs_playback_first_key(bs_core *core, bs_playback *p, char *state, size_t size);
void bs_playback_first_key_again(bs_playback *p);
void bs_playback_note(bs_core *core, bs_playback *p, const char *what);
const char *bs_playback_input_note(const bs_playback *p);
/* The hold: loaded and paused while the display switches and re-locks
 * (ticket 10). Back and stop end it; nothing else applies. */
bool bs_playback_holding(const bs_playback *p);
/* OK / Space / play_pause. */
void bs_playback_toggle_pause(bs_core *core, bs_playback *p);
/* Stops at once and returns to the page (also dismisses a start-failure
 * message): Back or stop while starting or in the hold, and Stop in "Stop
 * watching?". */
void bs_playback_stop(bs_core *core, bs_playback *p);
/* Ticket 68: Back (with nothing open for it to close) and stop, while
 * playing or paused, open "Stop watching?" (the exit_confirm screen with
 * BS_CONFIRM_STOP) over the playback screen, Keep watching focused. Opening
 * it pauses playback if it was playing; the display stays as it is. The
 * answer: Stop stops as bs_playback_stop; Keep watching (or Back) closes
 * it and plays on if it paused it, else it stays paused. While it is up
 * the Next Episode countdown can't fire. */
void bs_playback_answer_stop(bs_core *core, bs_playback *p, bool stop);
/* The dialog left the stack (answered, or closed under it). */
void bs_playback_stop_closed(bs_playback *p);
/* Every Action the playback screen gets, presses and releases
 * (playback_overlay.c, ticket 12): the Playback Overlay, seeking and
 * scrubbing, chapters, waking from the burn-in dim. With the overlay
 * hidden: OK/Space/play_pause pause and show it (focused on the progress
 * bar), Left/Right seek -/+10 s with the mini progress bar, Up/Down show
 * it focused on the buttons, Menu (the track picker, ticket 13), Back
 * and stop ask "Stop watching?" (ticket 68). Shown: on the bar Left/Right seek, Down goes to the buttons; on
 * the buttons Left/Right move between them, Up goes to the bar, OK
 * presses; Back hides it. Holding a seek key past 400 ms scrubs a preview
 * marker, seeking once on release; Back cancels. Shift (fast_modifier),
 * LB/RB (page_up/page_down) and FF/RW take 60 s taps and ~5% scrub steps.
 * REPEAT events are ignored. */
void bs_playback_on_input(bs_core *core, bs_playback *p, const bs_action_event *event);
/* Auto-play's part of the input (playback_autoplay.c, ticket 14), before
 * bs_playback_on_input: every press counts as someone being there (the
 * "Still watching?" count starts again). On an end screen OK plays its
 * Episode, or returns to the page when there's none, and Back / stop
 * return. With the Next Episode prompt up and the overlay hidden, OK plays
 * the next Episode now and Back dismisses the prompt (the file then ends
 * to the page). True when the event was taken. */
bool bs_playback_autoplay_input(bs_core *core, bs_playback *p, const bs_action_event *event);
/* The mouse (ticket 23): focus on the overlay's button `button` while the
 * overlay shows (and re-arm its hide); false otherwise. */
bool bs_playback_focus_button(bs_core *core, bs_playback *p, int button);
/* The screen is leaving the stack some other way (the core closing). */
void bs_playback_abandon(bs_core *core, bs_playback *p);
/* The app is closing (ticket 55): ends the session whatever is on top of
 * the playback screen (the track picker, an end screen), saving its Resume
 * Point, stopping the Player and asking the display back, now. Again, or
 * with nothing playing, is harmless. */
void bs_playback_close(bs_core *core, bs_playback *p);
void bs_playback_build_model(const bs_playback *p, bs_screen_model *model);

/* ---- Track selection and pickers (playback_tracks.c, ticket 13) ----------------
 * When the first frame is ready the audio and subtitle tracks are chosen by
 * core/track_rules.h's table (the remembered choices for the Movie or Series
 * first) and set on the Player before it unpauses. The track picker
 * (screens/track_picker.c) is an overlay opened by the Playback Overlay's
 * Audio and Subtitles buttons and by Menu; picking a track sets it and
 * remembers it in state.db as language + kind. */
typedef enum bs_picker_section {
    BS_PICKER_AUDIO = 1,
    BS_PICKER_SUBTITLES = 2,
} bs_picker_section;

typedef struct bs_track_picker_params {
    unsigned sections; /* bs_picker_section bits */
} bs_track_picker_params;

/* Pushes the picker (does nothing outside a running session, before the
 * track list is known, or over another overlay). */
void bs_playback_open_track_picker(bs_core *core, bs_playback *p, unsigned sections);
/* The picker's entries for the audio or subtitle tracks; free with
 * bs_track_menu_free. */
void bs_playback_track_menu(const bs_core *core, const bs_playback *p, bool audio, bool expanded, bs_track_menu *out);
/* Plays and remembers the track of `entry` (an entry of that menu). */
void bs_playback_pick_track(bs_core *core, bs_playback *p, bool audio, const bs_track_entry *entry);

#endif
