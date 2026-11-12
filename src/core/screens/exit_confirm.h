/*
 * The confirm dialog (exit_confirm.c): a question over the dimmed screen
 * beneath, with two buttons, the safe one first and focused, so a stray OK
 * never does the other. Back means the safe one.
 *   BS_CONFIRM_EXIT  "Exit bigscreen?" over a section, from Back on the
 *                    rail: No / Yes (quits). NULL params mean this.
 *   BS_CONFIRM_STOP  "Stop watching?" over the playback screen (ticket
 *                    68): Keep watching / Stop, answered through
 *                    bs_playback_answer_stop (core/playback.h). It takes
 *                    every press, so nothing reaches the film beneath;
 *                    play_pause means Keep watching.
 */
#ifndef BS_SCREEN_EXIT_CONFIRM_H
#define BS_SCREEN_EXIT_CONFIRM_H

typedef enum bs_confirm_kind {
    BS_CONFIRM_EXIT,
    BS_CONFIRM_STOP,
} bs_confirm_kind;

typedef struct bs_confirm_params {
    bs_confirm_kind kind;
} bs_confirm_params;

#endif
