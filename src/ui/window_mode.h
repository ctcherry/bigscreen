/*
 * Fullscreen or a normal window (Windows ticket 34): what the loop asks of
 * SDL and the OS, as a pure state machine (tests/ui/ runs it on every OS;
 * loop.c carries out what it returns).
 *
 *   - Fullscreen is SDL's borderless desktop fullscreen, covering the
 *     whole display, and always on top while the window has the focus. On
 *     losing it the window steps back (below the window that took it, no
 *     longer on top), so Alt+Tab, the Win key and another app are never
 *     hidden behind it; on gaining it, it is on top again.
 *   - Windowed is a normal, decorated, resizable window, never on top, at
 *     the size and place it last had this session (first time: two thirds
 *     of the display's usable area, centred).
 *   - toggle_fullscreen switches between the two, except while text input
 *     is on (Search: the key types there).
 *   - While fullscreen is wanted it is checked, and put back if SDL or the
 *     OS says it is lost: when SDL says it left fullscreen unasked, and
 *     after every Display mode switch, put-back or display event: at once,
 *     BS_WINDOW_MODE_RECHECK_MS later, and BS_WINDOW_MODE_LATE_MARGIN_MS
 *     past the longest configured re-lock hold (the TV and AVR re-lock for
 *     seconds after the switch returns; bs_window_mode_set_relock). A second unasked leave within
 *     BS_WINDOW_MODE_FIGHT_MS of putting it back is taken as the window
 *     manager's (or the user's, e.g. KWin's own shortcut): the window
 *     follows it into windowed mode rather than fight.
 */
#ifndef BS_UI_WINDOW_MODE_H
#define BS_UI_WINDOW_MODE_H

#include <stdbool.h>

#define BS_WINDOW_MODE_RECHECK_MS 1000.0
#define BS_WINDOW_MODE_LATE_MARGIN_MS 1500.0 /* the late check, this long past the longest re-lock hold */
/* The late check when the hold isn't known (no config): past the default
 * film hold, 5.5 s. */
#define BS_WINDOW_MODE_LATE_CHECK_MS (5500.0 + BS_WINDOW_MODE_LATE_MARGIN_MS)
#define BS_WINDOW_MODE_FIGHT_MS 2000.0
#define BS_WINDOW_MODE_CHECKS 3

/* What to do, as bits (loop.c applies them in this order). */
enum {
    BS_WM_NOT_TOPMOST = 1 << 0, /* step back: no longer on top, below the focused window */
    BS_WM_LEAVE = 1 << 1,       /* leave fullscreen, then place the window (bs_window_mode_windowed_rect) */
    BS_WM_TOPMOST = 1 << 2,     /* on top */
    BS_WM_ENTER = 1 << 3,       /* (re-)enter fullscreen */
    BS_WM_RAISE = 1 << 4,       /* make sure it has the focus */
};

typedef struct bs_window_rect {
    int x, y, w, h;
} bs_window_rect;

typedef struct bs_window_mode {
    bool fullscreen;    /* wanted */
    bool focused;       /* SDL's focus events */
    bool topmost;       /* as last asked */
    bool have_rect;     /* a windowed place this session */
    bs_window_rect rect;
    double reasserted_ms; /* the last put-back after an unasked leave; < 0 none */
    double checks[BS_WINDOW_MODE_CHECKS]; /* when to check fullscreen is intact; < 0 none */
    double late_check_ms; /* the last check, this long after a switch */
} bs_window_mode;

void bs_window_mode_init(bs_window_mode *m, bool fullscreen);
/* The longest re-lock hold the config sets (bs_display_longest_relock_ms),
 * which the late check waits past; <= 0 unknown, or no hold at all
 * (BS_WINDOW_MODE_LATE_CHECK_MS: a later check costs nothing). */
void bs_window_mode_set_relock(bs_window_mode *m, double longest_relock_ms);

/* toggle_fullscreen. 0 (ignored) while `text_input`. */
unsigned bs_window_mode_toggle(bs_window_mode *m, bool text_input);
/* SDL_EVENT_WINDOW_FOCUS_GAINED / _LOST. */
unsigned bs_window_mode_focus(bs_window_mode *m, bool focused);
/* SDL_EVENT_WINDOW_LEAVE_FULLSCREEN, with `still` whether SDL's flag is
 * set again by now (a leave the loop asked for, overtaken by a toggle). */
unsigned bs_window_mode_left(bs_window_mode *m, bool still, double now);
/* SDL_EVENT_WINDOW_ENTER_FULLSCREEN: one the loop didn't ask for (the
 * window manager's) is followed. */
unsigned bs_window_mode_entered(bs_window_mode *m);

/* A Display mode switch or put-back applied, or a display event: check
 * now and again later. */
void bs_window_mode_display_changed(bs_window_mode *m, double now);
/* The next check due, or -1. */
double bs_window_mode_next_check(const bs_window_mode *m);
/* Takes a check due at `now`: true when one is (the loop then reads the
 * window and calls bs_window_mode_checked). */
bool bs_window_mode_check_due(bs_window_mode *m, double now);
/* The check's answer: `intact` when SDL and the OS agree the window is
 * fullscreen (and on top, while focused). */
unsigned bs_window_mode_checked(bs_window_mode *m, bool intact);

/* The window was moved or resized while windowed (not maximised). */
void bs_window_mode_placed(bs_window_mode *m, bs_window_rect r);
/* Where the window goes on leaving fullscreen: its last place, else two
 * thirds of `usable` (the display's usable area), centred. */
bs_window_rect bs_window_mode_windowed_rect(const bs_window_mode *m, bs_window_rect usable);

#endif
