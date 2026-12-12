/*
 * The Playback Controller's insides, shared by its files:
 *   playback.c          starting, Watch State saves, stopping (ticket 09)
 *   playback_switch.c   display mode switch and hold (ticket 10)
 *   playback_overlay.c  Playback Overlay, seeking, burn-in (ticket 12)
 *   playback_tracks.c   track selection and pickers (ticket 13)
 *   playback_autoplay.c Episodes, Auto-play, Next Episode prompt (ticket 14)
 *   playback_failures.c failures, Unplayable, the watchdog (ticket 21)
 *   playback_loss.c     Display loss (Windows ticket 17)
 *   playback_presenting.c  not presenting (UL-3)
 * Each ticket keeps its fields in its own block of struct bs_playback and
 * its logic in its own file, calling the shared helpers below.
 */
#ifndef BS_PLAYBACK_INTERNAL_H
#define BS_PLAYBACK_INTERNAL_H

#include "core/action.h"
#include "core/info_rules.h"
#include "core/playback.h"
#include "core/util.h"

/* The most seconds taken from the Player (about 31 years): anything beyond
 * is a broken report, clamped before the conversion to ms (PB-20). */
#define BS_PB_MAX_PLAYER_S 1e9

struct bs_playback {
    /* -- starting, Watch State, stopping (ticket 09) -- */
    bool active; /* a session: the playback screen is on the stack */
    bs_playback_phase phase;
    char *key;
    char *title;
    char *message;
    bool player_loaded; /* the Player holds our file: stop it at the end */
    uint64_t load_id;   /* the id of our latest load (bs_player_load.id); 0 = none */
    bool art_paused;    /* we asked the Artwork port to hold downloads */
    bool loaded;        /* BS_PLAYER_LOADED arrived */
    bool played;        /* time-pos moved while playing: there is something to save */
    bool watched;       /* marked Watched during this session */
    bool finished;      /* played to its end, or Auto-play moved on from its credits: no Resume Point (PB-5) */
    bool mark_failed;   /* the last mark failed: the threshold waits for the next periodic save (PB-19) */
    int64_t position_ms; /* -1 = unknown */
    int64_t duration_ms; /* -1 = unknown */
    double percent;      /* -1 = unknown */
    int64_t save_due_ms; /* monotonic; -1 = none */

    /* -- display mode switch and hold (ticket 10) -- */
    /* The display, which outlives sessions (clear_session keeps it): what
     * bigscreen changed, and the request awaiting an answer. */
    struct bs_pb_display {
        enum { BS_PB_DISPLAY_IDLE, BS_PB_DISPLAY_SWITCHING, BS_PB_DISPLAY_RESTORING } pending;
        bool switched;             /* the display isn't at `original` because of us */
        bool switched_before;      /* `switched` as it was before the switch in flight */
        bool restore_when_answered; /* the session ended while a switch was in flight */
        bs_display_mode original;  /* the mode before the first switch */
        bs_display_mode from, to;  /* the change in flight */
        int64_t asked_ms;          /* monotonic: when the change in flight was asked for */
        int64_t settled_ms;        /* monotonic: when the TV/AVR has re-locked after our last change */
        /* Display loss (ticket 17, playback_loss.c). */
        char name[64];             /* the Display's name, as last reported */
        bool absent;               /* reported gone, not back yet */
        bool lost;                 /* absent past the grace: the switch ended, the window counts as hidden */
        bool grace;                /* the grace is running (not while a switch or its Settle hold is) */
        int64_t absent_since_ms;
        int64_t grace_due_ms;      /* when absence counts as loss, while `grace` */
        /* Ticket 52, with the Player's audio_release_ms > 0: no mode change
         * while the audio device may be open. */
        int64_t audio_open_until_ms; /* monotonic: INT64_MAX while audio plays; 0 = closed */
        int64_t restore_due_ms;      /* a restore put off until then; 0 = none */
        /* Ticket 52c, with the Player's release_audio: before each mode
         * change the Player closes the audio device, and the change waits
         * for its answer (at most audio_release_ms). */
        enum { BS_PB_RELEASE_NONE, BS_PB_RELEASE_ASKED, BS_PB_RELEASE_CLOSED, BS_PB_RELEASE_FAILED } release;
        bool release_stale;          /* audio played since it was asked: the answer doesn't count */
        int64_t release_asked_ms;    /* monotonic */
        /* HDR output's ticket 03: a file the catalog called HDR came with
         * no hdr_offer (this window can't send HDR: 8-bit, no colour
         * management), so the catalog no longer turns HDR on early. */
        bool hdr_unable;
        /* bigscreen asked for the Display's HDR on and hasn't put it back:
         * only then does it turn HDR off (HDR the Household turned on stays). */
        bool hdr_ours;
    } display;
    double content_fps;     /* from LOADED; 0 = unknown */
    /* An early switch, asked while the file loads from the catalog's frame
     * rate (bs_pb_switch_early): that rate until the first frame checks
     * it against mpv's, else 0. */
    double early_fps;
    bool early_failed;      /*   and it was answered failed() */
    int file_hdr;           /* the catalog's dynamic range: 1 HDR, 0 SDR, -1 unknown (ticket 03) */
    double early_wait_fps;  /* an early switch waiting for the audio device to close (ticket 52c); 0 = none */
    bool hold_waiting;      /* HOLD: waiting for the display's answer */
    int64_t hold_due_ms;    /* HOLD, not waiting: when audio and video start */
    bool quiet_wait;        /* HOLD until the audio device has closed, then decide (ticket 52) */
    char *hold_images[BS_IMAGE_ROLE_COUNT]; /* the hold screen's art */

    /* -- Display loss (ticket 17, playback_loss.c) -- */
    bool loss_paused;     /* paused by a loss: play runs the play-start switch again */
    bool reswitch_hold;   /* HOLD re-applies the switch (the mode was lost inside the grace, or
                           * changed under us); paused, and it stays paused after (ticket 260) */
    /* Ticket 241: the mode changed under us. Per file (clear_session). */
    bool mode_check_due;  /* a change came during a request or its Settle: checked once Settle is over */
    int mode_reswitches;  /* re-switches asked for, failed asks too (BS_DISPLAY_MODE_RESWITCH_MAX) */

    /* -- Not presenting (UL-3, playback_presenting.c) -- */
    /* Outlives sessions, as `display` does (clear_session keeps it). */
    struct bs_pb_presenting {
        bool stopped;        /* the loop says nothing is being shown */
        bool grace;          /* the grace is running (never during a mode change or its Settle) */
        bool away;           /* stopped past the grace */
        bool back_pending;   /* the loop says it presents again; not yet for BS_PRESENTING_AGAIN_MS */
        const char *why;     /* the loop's reason (static) */
        int64_t stopped_since_ms, grace_due_ms, back_due_ms;
    } presenting;
    bool start_waits_presenting; /* HOLD: an auto-started file's first frame waits for the output */
    bool begun;                  /* the file has started, or come up paused, once: a later start is a resume */

    /* -- Playback Overlay, seeking, burn-in (ticket 12) -- */
    /* Set from bs_pb_overlay_begin on; every deadline below is -1 = none. */
    const bs_clock_port *clock; /* the model's Ends at and settling seeks */
    bool ov_visible;
    int ov_focus;               /* -1 = the progress bar, else a button index */
    int64_t ov_hide_due_ms;     /* playing: hides 4 s after the last input */
    bool shift;                 /* fast_modifier is held */
    bool key_held;              /* a seek key is down (not the display hold) */
    bs_action hold_action;
    int hold_dir;               /* -1 back, +1 forward */
    bool hold_fast;             /* Shift, LB/RB, FF/RW: 60 s taps, ~5% steps */
    int64_t key_hold_due_ms;    /* the 400 ms hold threshold */
    bool scrubbing;             /* past it: the preview marker moves */
    int scrub_steps;
    int64_t scrub_step_due_ms;
    int64_t preview_ms;
    int64_t seek_target_ms;     /* the last seek, until time-pos catches up */
    int64_t seek_at_ms;
    int64_t mini_until_ms;
    bool dimmed;
    int64_t idle_since_ms;      /* paused: the last input (burn-in) */
    int64_t ends_refresh_due_ms; /* paused, overlay up: "Ends at" moves on */
    /* Chapters arrive before the first frame, so they live outside the
     * reset in bs_pb_overlay_begin; freed by bs_pb_overlay_free. */
    int64_t *chapter_ms;
    char **chapter_titles;      /* NULL entries for untitled ones (ticket 14: credits) */
    size_t chapter_count;

    /* -- track selection and pickers (ticket 13) -- */
    /* The file's tracks (a copy of the Player's list, strings owned) and
     * what plays now (0 = none/off). The tracks belong to the file, so they
     * are freed with the session (clear_session). */
    bs_player_track *tracks;
    size_t track_count;
    bool tracks_known;   /* a TRACK_LIST arrived */
    bool tracks_applied; /* the table's choice was made */
    int64_t cur_audio;
    int64_t cur_subtitles;
    /* Ticket 50: a kind is Auto (the rules chose it, or Auto was picked)
     * or the Household's pick; `chosen` when that pick is remembered (a
     * commentary is for this time only). */
    bool audio_auto, subtitles_auto;
    bool audio_chosen, subtitles_chosen;

    /* -- HDR output (ADR 0014) -- */
    bool hdr_on;    /* HDR allowed for this title: [playback] hdr_output and no remembered "off" */
    bool hdr_offer; /* the Player says the file could go out as HDR: the overlay's HDR item shows */

    /* -- the Info Panel (playback_info.c) -- */
    bool info_offered;   /* the Player can report stats: the overlay's Info button shows */
    bool info_open;
    int64_t info_due_ms; /* open: the next ask; -1 = none */
    bs_info_row info_rows[BS_INFO_ROWS]; /* from the latest answer */
    size_t info_row_count;

    /* -- Episodes, Auto-play, Next Episode prompt (ticket 14) -- */
    bs_subject_kind kind;       /* MOVIE or EPISODE */
    /* Episodes, from bs_pb_autoplay_on_start: */
    char *series_key;
    bs_ptr_list covered;        /* char *: every Episode on the file, p->key among them */
    int season;                 /* the file's last Episode's Season (0 = a special) */
    /* The regular Episode after the file's last one, by number. */
    struct bs_pb_next {
        enum { BS_PB_NEXT_NONE, BS_PB_NEXT_PLAYABLE, BS_PB_NEXT_MISSING, BS_PB_NEXT_UNPLAYABLE } status;
        bool new_season;        /* it opens the next Season */
        char *key;
        char *code;             /* "S2·E6" */
        char *heading;          /* "S2·E6 · Title" */
    } next;
    /* The Next Episode prompt. */
    int64_t credits_ms;         /* when it comes; -1 = not known yet */
    bool credits_to_eof;        /* no credits chapter (ticket 48): the countdown runs with the file to its end */
    int countdown_shown_s;      /*   ... and the whole seconds the model last showed */
    bool prompt_up;
    bool prompt_dismissed;      /* Back: the file ends to the page */
    int64_t countdown_due_ms;   /* playing: when Auto-play starts; -1 = paused or none */
    int64_t countdown_left_ms;  /* what's left of it */
    int64_t countdown_step_ms;  /* playing: when the shown seconds next change */
    /* BS_PLAYBACK_END: the stop screen; next.key is what its Play plays. */
    bs_playback_end end;
    char *end_title;
    /* Survives from one Episode to the next while Auto-play carries on
     * (clear_session keeps it; a fresh Play and the session's end clear
     * it). */
    struct bs_pb_chain {
        int autoplays;          /* consecutive Auto-plays with no input */
        bool played;            /* some Episode of the chain played: refresh the screens at the end */
        bool continuing;        /* the next Episode follows: keep the display's rate */
    } chain;

    /* -- failures, Unplayable, hung-share watchdog (ticket 21) -- */
    char *path;              /* the Media Share path being played */
    char *share_root;        /* its [[path_map]] rule's `to` */
    char *source_path;       /* the path as the Catalog Source reports it; NULL = unknown (no mark) */
    int64_t file_size;       /* as the catalog has them, -1 = unknown: */
    int64_t file_date_ms;    /*   what an Unplayable mark is tied to */
    bool from_start;
    uint64_t probe_id;       /* the start check in flight; 0 = none */
    bool share_wait;         /* another start check on this share is still out */
    int64_t stall_since_ms;  /* STARTING: when the check or load began; PLAYING: time-pos last moved; -1 = none */
    bool waiting;            /* "Waiting for the Media Share…" */
    bool cache_reading;      /* BS_PLAYER_CACHE_STATE said not idle: the demuxer waits on reads */
    char *heading;           /* MESSAGE: NULL = "Couldn't play <title>" */
    char *detail;            /* MESSAGE: the line under the reason */
    /* Start checks still out, which outlive sessions (clear_session keeps
     * them): a hung mount answers minutes later, and a second Play on the
     * same share waits for that answer instead of piling up threads. */
    struct bs_pb_probes {
        struct bs_pb_probe {
            uint64_t id;
            char *share_root;
        } *items;
        size_t count;
    } probes;

    /* -- Windows ticket 56: the first key of each session, logged -- */
    int64_t started_ms;      /* monotonic: Play (or the next Episode) */
    bool first_key_seen;
    const char *input_note;  /* what the playback screen did with the last press */

    /* -- ticket 68: "Stop watching?" (playback_overlay.c) -- */
    bool stop_asked;         /* the dialog is up over the playback screen */
    bool stop_resume;        /*   and it paused playback: Keep watching plays on */

    /* -- PB-2: an end screen or a message with nobody there -- */
    int64_t still_since_ms;  /* END, MESSAGE: monotonic, when it showed or the last press; the session
                              * ends BS_BURN_IN_STOP_MS later */
};

int64_t bs_pb_monotonic_now(const bs_core *core);
/* Seconds from the Player in ms: 0 for NaN and anything <= 0, at most
 * BS_PB_MAX_PLAYER_S (PB-20). */
int64_t bs_pb_ms_of_s(double s);
/* Saves the Resume Point (or Watched) by core/watch_rules.h's rules. */
void bs_pb_save(bs_core *core, bs_playback *p, const char *why);
/* An end screen or a message shows, or someone pressed a key on one: the
 * 30 minutes start again (PB-2). */
void bs_pb_still_from_now(bs_core *core, bs_playback *p);
/* Shows a one-sentence start failure (takes `message`). */
void bs_pb_show_failure(bs_core *core, bs_playback *p, char *message);
/* The first frame is ready and nothing holds the start: unpause and start
 * the periodic saves. */
void bs_pb_begin_playing(bs_core *core, bs_playback *p);
void bs_pb_start_saving(bs_core *core, bs_playback *p);
/* Mirrors a pause or resume into the session (saves on pause). When the
 * phase changes it logs one line, "paused <key>: <why>" or "playing <key>
 * again: <why>", so every pause and resume says what caused it (ticket 254).
 * `why` is for the log only. */
void bs_pb_set_paused(bs_core *core, bs_playback *p, bool paused, const char *why);
/* Play/Pause for `why` (the Household's press, Keep watching): pause or
 * play; after a Display loss, the play-start switch first (ticket 17). */
void bs_pb_toggle_pause_for(bs_core *core, bs_playback *p, const char *why);
/* Closes an overlay over the playback screen (the track picker, "Stop
 * watching?"): the session ends or changes under it. */
void bs_pb_close_overlays(bs_core *core);
/* Ends the session: save, stop the Player, release the art, pop the screen. */
void bs_pb_finish(bs_core *core, bs_playback *p, bool stop_player, bool pop, const char *why);
/* The earlier of two monotonic deadlines, where -1 means none. */
int64_t bs_pb_min_deadline(int64_t a, int64_t b);

/* Display mode switch and hold (playback_switch.c, ticket 10). */
/* Play pressed and the file found: the hold screen's art. */
void bs_pb_switch_on_play(bs_core *core, bs_playback *p);
/* The file is loading paused: if the catalog knows its frame rate and the
 * display doesn't match it, switch now, while mpv opens and decodes. */
void bs_pb_switch_early(bs_core *core, bs_playback *p, double catalog_fps);
/* The first frame is ready (BS_PLAYER_LOADED, still paused): switch if the
 * rate doesn't match and hold, or start now. After an early switch: hold
 * for its answer and Settle, and switch again if mpv's rate disagrees. */
void bs_pb_switch_on_loaded(bs_core *core, bs_playback *p, double fps);
bool bs_pb_switch_tick(bs_core *core, bs_playback *p, int64_t now_ms);
int64_t bs_pb_switch_deadline(const bs_playback *p);
/* Puts the display back to the mode it had before the first switch. Called
 * by bs_pb_finish at the end of a session; ticket 14 skips it between
 * Auto-played Episodes, so the film rate stays. */
void bs_pb_switch_restore(bs_core *core, bs_playback *p);
/* At closing: a restore put off for the audio device (ticket 52) is asked
 * now, and nothing more is put off. */
void bs_pb_switch_restore_now(bs_core *core, bs_playback *p);
/* The Player's audio starts or stops (ticket 52): the start, a pause, the
 * end of the session. */
void bs_pb_switch_audio_playing(bs_core *core, bs_playback *p, bool playing);
/* BS_PLAYER_AUDIO_RELEASED (ticket 52c), also between sessions: a mode
 * change waiting for the audio device goes ahead. True when the model
 * changed. */
bool bs_pb_switch_on_audio_released(bs_core *core, bs_playback *p, bool closed);
/* A restore put off for the audio device, also between sessions; -1 = none. */
int64_t bs_pb_switch_restore_deadline(const bs_playback *p);
void bs_pb_switch_build_model(const bs_playback *p, bs_screen_model *model);
/* Frees the session's part (not the display's). */
void bs_pb_switch_clear(bs_playback *p);
/* For playback_loss.c (ticket 17): */
bool bs_pb_switch_current_mode(const bs_core *core, bs_display_mode *out);
/* Decides the play-start switch for the loaded file, as at its first frame. */
void bs_pb_switch_decide(bs_core *core, bs_playback *p);
/* Holds until the Display port answers (with the safety timeout). */
void bs_pb_switch_hold_waiting(bs_core *core, bs_playback *p);
/* Audio and video start now (the end of the hold); for a file waiting for
 * presenting (playback_presenting.c). */
void bs_pb_switch_start_now(bs_core *core, bs_playback *p);

/* Display loss (playback_loss.c, ticket 17): the grace, pausing, the
 * backstop on return and the switch again on play. */
int64_t bs_pb_loss_deadline(const bs_playback *p);
bool bs_pb_loss_tick(bs_core *core, bs_playback *p, int64_t now_ms);
/* The first frame is ready while the Display is lost: it stays paused,
 * with nothing switched. True when taken. */
bool bs_pb_loss_on_loaded(bs_core *core, bs_playback *p);
/* Play pressed while paused: after a loss, the play-start switch runs
 * again (with its Settle hold). True when taken. */
bool bs_pb_loss_resume(bs_core *core, bs_playback *p);
/* An answer started a Settle window: a grace already running for a
 * Display that is gone waits for it again (PB-13). */
void bs_pb_loss_settle_started(bs_playback *p);
/* A re-switch hold is over: it stays paused until Play, the overlay up
 * (ticket 260). True when taken (the start's own hold isn't). */
bool bs_pb_loss_hold_over(bs_core *core, bs_playback *p);
/* Paused at the first frame without having played: the overlay starts and
 * comes up, as on any pause (Display loss, not presenting). `why` as for
 * bs_pb_set_paused. */
void bs_pb_pause_unstarted(bs_core *core, bs_playback *p, const char *why);

/* Not presenting (playback_presenting.c, UL-3): the grace, the pause, the
 * hold of an auto-started file and the one-second return. */
int64_t bs_pb_presenting_deadline(const bs_playback *p);
bool bs_pb_presenting_tick(bs_core *core, bs_playback *p, int64_t now_ms);
/* What a file about to start does (from start_playing). */
typedef enum { BS_PB_START_NOW, BS_PB_START_PAUSED, BS_PB_START_WAIT } bs_pb_start_when;
bs_pb_start_when bs_pb_presenting_start(const bs_playback *p);

/* playback_tracks.c (ticket 13). */
/* BS_PLAYER_LOADED arrived (p->loaded is set), before the hold or the
 * start: applies the chosen tracks if the list is known. */
void bs_pb_tracks_on_loaded(bs_core *core, bs_playback *p);
/* BS_PLAYER_TRACK_LIST; true when the model changed. If it came after
 * LOADED it is applied now. */
bool bs_pb_tracks_on_list(bs_core *core, bs_playback *p, const bs_player_event *e);
/* Frees the session's tracks (from clear_session). */
void bs_pb_tracks_free(bs_playback *p);

/* playback_overlay.c (ticket 12), called from playback.c: */
/* Playing starts (from bs_pb_begin_playing): the overlay's state resets. */
void bs_pb_overlay_begin(bs_core *core, bs_playback *p);
/* The session's phase went PLAYING <-> PAUSED (from bs_pb_set_paused). */
void bs_pb_overlay_paused_changed(bs_core *core, bs_playback *p);
/* The session leaves playing or paused for a hold, which takes every key
 * and release: a held seek key is cancelled and Shift let go (PB-11). */
void bs_pb_overlay_drop_keys(bs_core *core, bs_playback *p);
/* BS_PLAYER_CHAPTER_LIST; true when the model changed. */
bool bs_pb_overlay_set_chapters(bs_playback *p, const bs_player_event *e);
/* A new time-pos is stored: a seek it has reached is over (Codex KP-7). */
void bs_pb_overlay_on_position(bs_playback *p);
/* Frees what the overlay holds (from clear_session). */
void bs_pb_overlay_free(bs_playback *p);
int64_t bs_pb_overlay_next_deadline_ms(const bs_playback *p);
/* May end the session (30 min paused). */
bool bs_pb_overlay_tick(bs_core *core, bs_playback *p, int64_t now_ms);
void bs_pb_overlay_build_model(const bs_playback *p, bs_screen_model *model, bs_model_playback *out);

/* playback_info.c (the Info Panel), called from playback.c and
 * playback_overlay.c: */
/* Playing starts (from bs_pb_overlay_begin): closed, offered when the
 * Player can report stats. */
void bs_pb_info_begin(bs_core *core, bs_playback *p);
/* The overlay's Info button: opens it (asking the Player at once) or
 * closes it. */
void bs_pb_info_toggle(bs_core *core, bs_playback *p);
/* Back with the overlay hidden, and the burn-in dim. */
void bs_pb_info_close(bs_playback *p);
/* BS_PLAYER_STATS; true when the model changed. */
bool bs_pb_info_on_stats(bs_playback *p, const bs_player_event *e);
int64_t bs_pb_info_deadline(const bs_playback *p);
bool bs_pb_info_tick(bs_core *core, bs_playback *p, int64_t now_ms);
void bs_pb_info_build_model(const bs_playback *p, bs_model_playback *out);

/* Starts the file of `subject` in the session (the playback screen is on
 * the stack already): what Play does after pushing it, and what Auto-play
 * does for the next Episode. The chain and the display stay. */
void bs_pb_start(bs_core *core, bs_playback *p, const bs_subject *subject, bool from_start);
/* Marks every Episode on the file (or the Movie) Watched, now. */
void bs_pb_mark_watched(bs_core *core, bs_playback *p, const char *why);

/* playback_autoplay.c (ticket 14), called from playback.c and
 * playback_overlay.c: */
/* An Episode starts: its Series, the Episodes on its file, its heading
 * (p->title) and the Episode after it. False if it isn't known. */
bool bs_pb_autoplay_on_start(bs_core *core, bs_playback *p);
/* time-pos, duration or chapters moved: the prompt comes or goes. */
bool bs_pb_autoplay_on_position(bs_core *core, bs_playback *p);
/* The session's phase went PLAYING <-> PAUSED: the countdown holds. */
void bs_pb_autoplay_paused_changed(bs_core *core, bs_playback *p);
/* The file played to its end (the Player is done with it): true when
 * Auto-play took over (the next Episode, or an end screen). */
bool bs_pb_autoplay_on_eof(bs_core *core, bs_playback *p);
int64_t bs_pb_autoplay_next_deadline_ms(const bs_playback *p);
bool bs_pb_autoplay_tick(bs_core *core, bs_playback *p, int64_t now_ms);
/* The overlay's Next Episode button: its label ("Next Episode", or
 * "S3·E1" on a Season's last Episode), NULL when hidden; and its press. */
const char *bs_pb_autoplay_button_label(const bs_playback *p);
void bs_pb_autoplay_next_now(bs_core *core, bs_playback *p);
void bs_pb_autoplay_build_model(const bs_playback *p, bs_screen_model *model, bs_model_playback *out);
/* Frees the session's part (not the chain). */
void bs_pb_autoplay_clear(bs_playback *p);

/* playback_failures.c (ticket 21): the start check, the reasons, Unplayable
 * marks and the hung-share watchdog. */
/* The file is found and mapped (takes `path`): check it opens, through the
 * asynchronous probe, then load it (bs_pb_load). */
void bs_pb_fail_check(bs_core *core, bs_playback *p, char *path, const char *share_root);
/* The check passed: load the file paused (playback.c). */
void bs_pb_load(bs_core *core, bs_playback *p);
/* The first frame is ready: playing works, so the file's mark goes. */
void bs_pb_fail_on_loaded(bs_core *core, bs_playback *p);
/* BS_PLAYER_END_FILE. Before the first frame: classified, shown, marked.
 * After it, an error, or an early end of file with an error mpv logged:
 * saved at the last good position, "Playback stopped: <reason>". True
 * when it handled the end (otherwise the file ended normally). */
bool bs_pb_fail_on_end(bs_core *core, bs_playback *p, const bs_player_event *e);
/* The last position is short of the end by the early-end rule: well before
 * the duration (PB-3). False while either is unknown. */
bool bs_pb_fail_ended_early(const bs_playback *p);
/* time-pos moved, or PLAYING began again (resume, the first frame). */
bool bs_pb_fail_on_progress(bs_core *core, bs_playback *p);
void bs_pb_fail_on_cache(bs_playback *p, bool idle);
int64_t bs_pb_fail_deadline(const bs_playback *p);
bool bs_pb_fail_tick(bs_core *core, bs_playback *p, int64_t now_ms);
void bs_pb_fail_build_model(const bs_playback *p, bs_model_playback *out);
/* Frees the session's part (from clear_session), and the probes list. */
void bs_pb_fail_clear(bs_playback *p);
void bs_pb_fail_free_probes(bs_playback *p);

/* What per-title choices (tracks, HDR) are remembered under: the Series
 * for an Episode, else the Movie. The caller frees it. */
char *bs_pb_scope_key(const bs_playback *p);

#endif
