/*
 * The pad half of the Input Mapper (spec module 3, ticket 23): raw gamepad
 * events in, what they mean out. The layout is fixed (Xbox, wayfinder 19),
 * so there is no config here; the platform turns SDL's gamepad events into
 * bs_raw_pad and the core decides what each intent does where.
 *
 *   d-pad, left stick   directions, held (the Input Mapper's repeat)
 *   LB / RB             page_up / page_down, held (in playback: ±60 s and
 *                       the fast scrub, through the releases)
 *   A                   select, on press (no long-press)
 *   B                   back
 *   Y, Start (☰)        menu
 *   View (Back/Select)  search on release; held 500 ms, show_help (the
 *                       keys overlay, ticket 36), through the Input Mapper
 *   X                   delete a character in Search
 *   LT / RT             previous / next letter in the grids, chapter in
 *                       playback
 *   L3, R3, right stick, Guide, anything else: nothing
 *
 * The left stick is four-way: it presses at BS_STICK_PRESS (50%) on the
 * dominant axis and releases below BS_STICK_RELEASE (35%). While one
 * direction is held, the other axis takes over only once it is past the
 * press mark and ahead of the held axis by BS_STICK_SWITCH_MARGIN, so a
 * stick near the diagonal doesn't flicker; then the old direction is
 * released and the new one pressed. The triggers use the same two marks.
 */
#ifndef BS_PAD_MAPPER_H
#define BS_PAD_MAPPER_H

#include <stdbool.h>

#include "core/action.h"

typedef enum bs_pad_button {
    BS_PAD_A,
    BS_PAD_B,
    BS_PAD_X,
    BS_PAD_Y,
    BS_PAD_VIEW,  /* Back / Select / ⧉ */
    BS_PAD_START, /* ☰ */
    BS_PAD_GUIDE,
    BS_PAD_L3,
    BS_PAD_R3,
    BS_PAD_LB,
    BS_PAD_RB,
    BS_PAD_DPAD_UP,
    BS_PAD_DPAD_DOWN,
    BS_PAD_DPAD_LEFT,
    BS_PAD_DPAD_RIGHT,
    BS_PAD_OTHER, /* paddles, touchpad, misc */
    BS_PAD_BUTTON_COUNT
} bs_pad_button;

typedef enum bs_pad_axis {
    BS_PAD_LEFT_X,  /* -32768 (left) .. 32767 (right) */
    BS_PAD_LEFT_Y,  /* -32768 (up) .. 32767 (down), as SDL */
    BS_PAD_RIGHT_X,
    BS_PAD_RIGHT_Y,
    BS_PAD_LT, /* 0 .. 32767 */
    BS_PAD_RT,
    BS_PAD_AXIS_COUNT
} bs_pad_axis;

typedef enum bs_raw_pad_kind {
    BS_RAW_PAD_BUTTON,
    BS_RAW_PAD_AXIS,
    BS_RAW_PAD_REMOVED, /* the pad went away: whatever it held is released */
} bs_raw_pad_kind;

/* One gamepad event. `pad` is any stable id (SDL's instance id). */
typedef struct bs_raw_pad {
    bs_raw_pad_kind kind;
    unsigned pad;
    int control; /* a bs_pad_button or bs_pad_axis */
    bool down;   /* buttons */
    int value;   /* axes */
} bs_raw_pad;

#define BS_STICK_PRESS 0.50
#define BS_STICK_RELEASE 0.35
#define BS_STICK_SWITCH_MARGIN 0.10

typedef enum bs_pad_intent_kind {
    BS_PAD_INTENT_HELD,  /* `action` held (down) or let go, from `source` */
    BS_PAD_INTENT_TAP,   /* `action`: a press and its release, at once */
    BS_PAD_INTENT_LETTER_OR_CHAPTER, /* `step` -1 (LT) or +1 (RT) */
    BS_PAD_INTENT_DELETE, /* X */
} bs_pad_intent_kind;

typedef struct bs_pad_intent {
    bs_pad_intent_kind kind;
    bs_action action;
    bool down;
    const char *source; /* HELD: "pad0:dpad_up", "pad0:stick_left", "pad0:lb"; valid during the call */
    int step;
} bs_pad_intent;

typedef void (*bs_pad_emit_fn)(void *user, const bs_pad_intent *intent);

typedef struct bs_pad_mapper bs_pad_mapper;

bs_pad_mapper *bs_pad_mapper_new(void);
void bs_pad_mapper_free(bs_pad_mapper *m);
void bs_pad_mapper_on_event(bs_pad_mapper *m, const bs_raw_pad *event, bs_pad_emit_fn emit, void *user);

#endif
