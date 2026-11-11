#include "core/pad_mapper.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "core/util.h"

#define AXIS_FULL 32767.0
#define NO_DIR (-1)

typedef struct pad_state {
    unsigned id;
    bool down[BS_PAD_BUTTON_COUNT];
    int axis[BS_PAD_AXIS_COUNT];
    int stick;           /* the held stick direction (a bs_action), or NO_DIR */
    bool trigger[2];     /* LT, RT past the press mark */
} pad_state;

struct bs_pad_mapper {
    pad_state *pads;
    size_t count, cap;
};

bs_pad_mapper *bs_pad_mapper_new(void) { return bs_xcalloc(1, sizeof(bs_pad_mapper)); }

void bs_pad_mapper_free(bs_pad_mapper *m)
{
    if (!m)
        return;
    free(m->pads);
    free(m);
}

static pad_state *pad_of(bs_pad_mapper *m, unsigned id, bool create)
{
    for (size_t i = 0; i < m->count; i++)
        if (m->pads[i].id == id)
            return &m->pads[i];
    if (!create)
        return NULL;
    if (m->count == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 4;
        m->pads = bs_xrealloc(m->pads, m->cap * sizeof *m->pads);
    }
    pad_state *p = &m->pads[m->count++];
    *p = (pad_state){.id = id, .stick = NO_DIR};
    return p;
}

/* ---- Emitting ---------------------------------------------------------------- */

static void held(unsigned pad, const char *what, bs_action action, bool down, bs_pad_emit_fn emit, void *user)
{
    char source[48];
    snprintf(source, sizeof source, "pad%u:%s", pad, what);
    emit(user, &(bs_pad_intent){.kind = BS_PAD_INTENT_HELD, .action = action, .down = down, .source = source});
}

static void tap(bs_action action, bs_pad_emit_fn emit, void *user)
{
    emit(user, &(bs_pad_intent){.kind = BS_PAD_INTENT_TAP, .action = action});
}

static const char *stick_name(int dir)
{
    switch (dir) {
    case BS_ACTION_UP:
        return "stick_up";
    case BS_ACTION_DOWN:
        return "stick_down";
    case BS_ACTION_LEFT:
        return "stick_left";
    default:
        return "stick_right";
    }
}

/* ---- Buttons ----------------------------------------------------------------- */

/* The held buttons: what they hold and their source name. */
static bool held_button(int b, bs_action *action, const char **name)
{
    switch (b) {
    case BS_PAD_DPAD_UP:
        *action = BS_ACTION_UP, *name = "dpad_up";
        return true;
    case BS_PAD_DPAD_DOWN:
        *action = BS_ACTION_DOWN, *name = "dpad_down";
        return true;
    case BS_PAD_DPAD_LEFT:
        *action = BS_ACTION_LEFT, *name = "dpad_left";
        return true;
    case BS_PAD_DPAD_RIGHT:
        *action = BS_ACTION_RIGHT, *name = "dpad_right";
        return true;
    case BS_PAD_LB:
        *action = BS_ACTION_PAGE_UP, *name = "lb";
        return true;
    case BS_PAD_RB:
        *action = BS_ACTION_PAGE_DOWN, *name = "rb";
        return true;
    case BS_PAD_VIEW: /* a tap searches, a hold shows the keys (the Input Mapper's long-press) */
        *action = BS_ACTION_SEARCH, *name = "view";
        return true;
    default:
        return false;
    }
}

static void on_button(pad_state *p, int b, bool down, bs_pad_emit_fn emit, void *user)
{
    if (b < 0 || b >= BS_PAD_BUTTON_COUNT || p->down[b] == down)
        return; /* a repeated edge says nothing new */
    p->down[b] = down;
    bs_action action;
    const char *name;
    if (held_button(b, &action, &name)) {
        held(p->id, name, action, down, emit, user);
        return;
    }
    if (!down)
        return; /* the rest act on press */
    switch (b) {
    case BS_PAD_A:
        tap(BS_ACTION_SELECT, emit, user);
        break;
    case BS_PAD_B:
        tap(BS_ACTION_BACK, emit, user);
        break;
    case BS_PAD_Y:
    case BS_PAD_START:
        tap(BS_ACTION_MENU, emit, user);
        break;
    case BS_PAD_X:
        emit(user, &(bs_pad_intent){.kind = BS_PAD_INTENT_DELETE});
        break;
    default:
        break; /* Guide (Steam's), L3, R3 and the rest: nothing */
    }
}

/* ---- The left stick and the triggers ------------------------------------------- */

static double norm(int v) { return (double)v / AXIS_FULL; }

/* A mark in whole axis units, as SDL reports them: 50% is 16383. */
static double mark(double fraction) { return floor(fraction * AXIS_FULL) / AXIS_FULL; }

/* How far the stick points towards `dir` (negative = away). */
static double toward(const pad_state *p, int dir)
{
    switch (dir) {
    case BS_ACTION_UP:
        return -norm(p->axis[BS_PAD_LEFT_Y]);
    case BS_ACTION_DOWN:
        return norm(p->axis[BS_PAD_LEFT_Y]);
    case BS_ACTION_LEFT:
        return -norm(p->axis[BS_PAD_LEFT_X]);
    default:
        return norm(p->axis[BS_PAD_LEFT_X]);
    }
}

static bool vertical(int dir) { return dir == BS_ACTION_UP || dir == BS_ACTION_DOWN; }

static void update_stick(pad_state *p, bs_pad_emit_fn emit, void *user)
{
    double x = norm(p->axis[BS_PAD_LEFT_X]), y = norm(p->axis[BS_PAD_LEFT_Y]);
    double ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    /* The dominant axis's direction. */
    bool vert = ay > ax;
    int dominant = vert ? (y < 0 ? BS_ACTION_UP : BS_ACTION_DOWN) : (x < 0 ? BS_ACTION_LEFT : BS_ACTION_RIGHT);
    double dominant_mag = vert ? ay : ax;

    int want = p->stick;
    if (p->stick == NO_DIR) {
        if (dominant_mag >= mark(BS_STICK_PRESS))
            want = dominant;
    } else {
        double held_mag = toward(p, p->stick);
        if (held_mag < mark(BS_STICK_RELEASE))
            want = NO_DIR;
        if (dominant != p->stick && dominant_mag >= mark(BS_STICK_PRESS)) {
            /* Snapped through to the other side of the same axis, or the
             * other axis clearly took over. */
            bool same_axis = vertical(dominant) == vertical(p->stick);
            if (same_axis || held_mag < mark(BS_STICK_RELEASE) || dominant_mag >= held_mag + BS_STICK_SWITCH_MARGIN)
                want = dominant;
        }
    }
    if (want == p->stick)
        return;
    if (p->stick != NO_DIR)
        held(p->id, stick_name(p->stick), (bs_action)p->stick, false, emit, user);
    p->stick = want;
    if (want != NO_DIR)
        held(p->id, stick_name(want), (bs_action)want, true, emit, user);
}

static void update_trigger(pad_state *p, int which, bs_pad_emit_fn emit, void *user)
{
    double v = norm(p->axis[which == 0 ? BS_PAD_LT : BS_PAD_RT]);
    if (!p->trigger[which] && v >= mark(BS_STICK_PRESS)) {
        p->trigger[which] = true;
        emit(user, &(bs_pad_intent){.kind = BS_PAD_INTENT_LETTER_OR_CHAPTER, .step = which == 0 ? -1 : 1});
    } else if (p->trigger[which] && v < mark(BS_STICK_RELEASE)) {
        p->trigger[which] = false;
    }
}

static void on_axis(pad_state *p, int axis, int value, bs_pad_emit_fn emit, void *user)
{
    if (axis < 0 || axis >= BS_PAD_AXIS_COUNT)
        return;
    p->axis[axis] = value;
    if (axis == BS_PAD_LEFT_X || axis == BS_PAD_LEFT_Y)
        update_stick(p, emit, user);
    else if (axis == BS_PAD_LT)
        update_trigger(p, 0, emit, user);
    else if (axis == BS_PAD_RT)
        update_trigger(p, 1, emit, user);
    /* the right stick: nothing */
}

static void on_removed(bs_pad_mapper *m, pad_state *p, bs_pad_emit_fn emit, void *user)
{
    for (int b = 0; b < BS_PAD_BUTTON_COUNT; b++)
        if (p->down[b])
            on_button(p, b, false, emit, user);
    if (p->stick != NO_DIR)
        held(p->id, stick_name(p->stick), (bs_action)p->stick, false, emit, user);
    *p = m->pads[--m->count];
}

void bs_pad_mapper_on_event(bs_pad_mapper *m, const bs_raw_pad *event, bs_pad_emit_fn emit, void *user)
{
    pad_state *p = pad_of(m, event->pad, event->kind != BS_RAW_PAD_REMOVED);
    if (!p)
        return;
    switch (event->kind) {
    case BS_RAW_PAD_BUTTON:
        on_button(p, event->control, event->down, emit, user);
        break;
    case BS_RAW_PAD_AXIS:
        on_axis(p, event->control, event->value, emit, user);
        break;
    case BS_RAW_PAD_REMOVED:
        on_removed(m, p, emit, user);
        break;
    }
}
