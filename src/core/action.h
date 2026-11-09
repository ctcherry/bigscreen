/*
 * Actions: what the Household asked for, independent of the device. The
 * Input Mapper (ticket 22) turns keys, remote buttons, the pad and the
 * mouse into these; the core consumes them with bs_core_on_action().
 *
 * The full list is fixed by the spec (Contracts → Actions). Names are the
 * ones used in the [keys] config section.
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
    X(FAST_MODIFIER, "fast_modifier")

typedef enum bs_action {
#define BS_ACTION_ENUM(id, name) BS_ACTION_##id,
    BS_ACTION_LIST(BS_ACTION_ENUM)
#undef BS_ACTION_ENUM
        BS_ACTION_COUNT
} bs_action;

/* One Action as delivered to the core. Later tickets append fields here
 * (for example whether it is an Input Mapper repeat, or the release of a
 * held fast_modifier) without changing the call sites. */
typedef struct bs_action_event {
    bs_action action;
} bs_action_event;

/* "page_up" etc.; NULL for an out-of-range value. */
const char *bs_action_name(bs_action action);
/* The reverse, for [keys]; false for an unknown name. */
bool bs_action_from_name(const char *name, bs_action *out);
/* up/down/left/right */
bool bs_action_is_direction(bs_action action);

#endif
