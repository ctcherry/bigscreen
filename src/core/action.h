/*
 * Actions: what the Household asked for, independent of the device. The
 * Input Mapper (ticket 22) turns keys, remote buttons, the pad and the
 * mouse into these; the core consumes them with bs_core_on_action().
 *
 * The list is the spec's (Contracts → Actions) plus toggle_fullscreen
 * (Windows ticket 34: fullscreen or a normal window, the platform loop's
 * to carry out) and show_help (Windows ticket 36: the keys overlay, the
 * core's own). Names are the ones used in the [keys] config section.
 */
#ifndef BS_ACTION_H
#define BS_ACTION_H

#include <stdbool.h>

/* X(ENUM_SUFFIX, "config name") */
#define BS_ACTION_LIST(X)                                                                  \
    X(UP, "up")                                                                            \
    X(DOWN, "down")                                                                        \
    X(LEFT, "left")                                                                        \
    X(RIGHT, "right")                                                                      \
    X(SELECT, "select")                                                                    \
    X(BACK, "back")                                                                        \
    X(MENU, "menu")                                                                        \
    X(SEARCH, "search")                                                                    \
    X(HOME, "home")                                                                        \
    X(FIRST, "first")                                                                      \
    X(LAST, "last")                                                                        \
    X(PAGE_UP, "page_up")                                                                  \
    X(PAGE_DOWN, "page_down")                                                              \
    X(PLAY_PAUSE, "play_pause")                                                            \
    X(STOP, "stop")                                                                        \
    X(SEEK_FORWARD, "seek_forward")                                                        \
    X(SEEK_BACK, "seek_back")                                                              \
    X(FAST_FORWARD, "fast_forward")                                                        \
    X(REWIND, "rewind")                                                                    \
    X(NEXT_CHAPTER, "next_chapter")                                                        \
    X(PREV_CHAPTER, "prev_chapter")                                                        \
    X(FAST_MODIFIER, "fast_modifier")                                                      \
    X(TOGGLE_FULLSCREEN, "toggle_fullscreen")                                              \
    X(SHOW_HELP, "show_help")

typedef enum bs_action {
#define BS_ACTION_ENUM(id, name) BS_ACTION_##id,
    BS_ACTION_LIST(BS_ACTION_ENUM)
#undef BS_ACTION_ENUM
        BS_ACTION_COUNT
} bs_action;

/* Which edge of a key (button, remote key) an Action event is. PRESS is 0,
 * so `{.action = a}` is a press. The loop sends RELEASE when a mapped key
 * comes up; only screens that ask for releases (bs_screen_ops
 * .wants_releases) see them, so every other screen acts on presses alone.
 * REPEAT is the Input Mapper's own repeat of a held direction or page_*
 * (ticket 22); it reaches every screen like PRESS, except that the playback
 * screen ignores it. */
typedef enum bs_action_phase {
    BS_ACTION_PRESS,
    BS_ACTION_RELEASE,
    BS_ACTION_REPEAT,
} bs_action_phase;

/* One Action as delivered to the core. Later tickets append fields here
 * without changing the call sites. */
typedef struct bs_action_event {
    bs_action action;
    bs_action_phase phase; /* appended by ticket 12 */
    /* Appended by Windows ticket 54: a select from the keyboard's Enter
     * (Return or Keypad Enter by SDL's name), not a remote's OK or the
     * pad's A. Search's field reads it; everything else ignores it. */
    bool from_enter;
} bs_action_event;

/* "page_up" etc.; NULL for an out-of-range value. */
const char *bs_action_name(bs_action action);
/* The reverse, for [keys]; false for an unknown name. */
bool bs_action_from_name(const char *name, bs_action *out);
/* up/down/left/right */
bool bs_action_is_direction(bs_action action);
/* Where `first` and `last` go in a list of `count` items: 0 for first,
 * count - 1 for last; -1 for any other Action or an empty list. */
int bs_action_list_end(bs_action action, int count);

#endif
