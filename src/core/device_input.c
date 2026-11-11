/*
 * The pad and the mouse at the core's seam (ticket 23): bs_core_on_pad,
 * bs_core_on_mouse and bs_core_focus (core.h). The pad's fixed layout is
 * pad_mapper.c; this file decides what its intents and the mouse's clicks,
 * wheel and hover do on the screen that is up.
 */
#include <string.h>

#include "core/core.h"
#include "core/core_internal.h"
#include "core/edge_scroll.h"
#include "core/log.h"
#include "core/pad_mapper.h"
#include "core/rail.h"
#include "core/screens/poster_grid.h"
#include "core/screens/screen.h"

#define MAX_WHEEL_STEPS 10 /* per event: a flung wheel doesn't run away */
#define WHEEL_SLACK 1e-4   /* of a notch: fractions that add up to one (0.7 + 0.3) step */

static const bs_screen_ops *ops_of(const bs_screen *screen) { return bs_screen_table[screen->kind]; }

static void tap(bs_core *core, bs_action action)
{
    bs_core_on_action(core, &(bs_action_event){.action = action, .phase = BS_ACTION_PRESS});
    bs_core_on_action(core, &(bs_action_event){.action = action, .phase = BS_ACTION_RELEASE});
}

/* ---- The pad ------------------------------------------------------------------------ */

/* LT/RT: a chapter in playback, a letter in the Movies and Series grids
 * (sorted A–Z), nothing elsewhere. */
static void letter_or_chapter(bs_core *core, int step)
{
    bs_screen *top = bs_core_top_screen(core);
    if (!top)
        return;
    if (top->kind == BS_SCREEN_playback) {
        tap(core, step < 0 ? BS_ACTION_PREV_CHAPTER : BS_ACTION_NEXT_CHAPTER);
        return;
    }
    if (bs_core_overlay_on_top(core) || bs_core_rail(core)->focused)
        return;
    if (bs_poster_grid_letter_step(top, step))
        bs_core_model_changed(core);
}

/* X: one character off the query, where text is typed (Search). */
static void delete_char(bs_core *core)
{
    const bs_screen_model *m = bs_core_model(core);
    if (m->wants_text)
        bs_core_on_text(core, "\b");
}

static void on_intent(void *user, const bs_pad_intent *intent)
{
    bs_core *core = user;
    switch (intent->kind) {
    case BS_PAD_INTENT_HELD:
        bs_core_on_held_action(core, intent->source, intent->action, intent->down);
        break;
    case BS_PAD_INTENT_TAP:
        tap(core, intent->action);
        break;
    case BS_PAD_INTENT_LETTER_OR_CHAPTER:
    case BS_PAD_INTENT_DELETE:
        /* Not Actions, so the keys overlay (ticket 36) takes them here. */
        if (bs_core_help_shown(core))
            bs_core_help_input(core, false);
        else if (intent->kind == BS_PAD_INTENT_DELETE)
            delete_char(core);
        else
            letter_or_chapter(core, intent->step);
        break;
    }
}

void bs_core_on_pad(bs_core *core, const bs_raw_pad *event)
{
    bs_pad_mapper_on_event(bs_core_pad_mapper(core), event, on_intent, core);
}

/* ---- Focus by pointer ------------------------------------------------------------------ */

static bool target_present(const bs_pointer_target *t) { return t->section >= 0 || t->section == BS_TARGET_RAIL; }

/* The section a target names in the current model, or NULL (the wrong
 * layer, or out of range). */
static const bs_model_section *target_section(const bs_screen_model *m, const bs_pointer_target *t)
{
    if (t->section < 0 || t->item < 0 || t->overlay != m->overlay.active)
        return NULL;
    const bs_model_section *sections = t->overlay ? m->overlay.sections : m->sections;
    size_t count = t->overlay ? m->overlay.section_count : m->section_count;
    if ((size_t)t->section >= count || (size_t)t->item >= sections[t->section].item_count)
        return NULL;
    return &sections[t->section];
}

static bool focused_at(const bs_screen_model *m, const bs_pointer_target *t)
{
    bs_focus f = t->overlay ? m->overlay.focus : m->focus;
    return f.section == t->section && f.item == t->item;
}

bool bs_core_focus(bs_core *core, const bs_pointer_target *target)
{
    if (bs_core_help_shown(core))
        return false; /* the keys overlay covers everything (ticket 36) */
    const bs_screen_model *m = bs_core_model(core);
    bs_rail *rail = bs_core_rail(core);
    if (target->section == BS_TARGET_RAIL) {
        if (m->overlay.active)
            return false;
        if (m->rail.focused && m->rail.focus_entry == target->item)
            return true;
        if (!bs_rail_focus(core, rail, target->item))
            return false;
        bs_core_model_changed(core);
        return true;
    }
    const bs_model_section *section = target_section(m, target);
    if (!section)
        return false;
    if (!m->rail.focused && focused_at(m, target))
        return true;
    bs_screen *top = bs_core_top_screen(core);
    if (!top || !ops_of(top)->on_focus)
        return false;
    if (!ops_of(top)->on_focus(core, top, section->kind, target->section, target->item))
        return false;
    if (!target->overlay)
        rail->focused = false;
    bs_core_model_changed(core);
    return true;
}

/* ---- The mouse ------------------------------------------------------------------------- */

static void click(bs_core *core, const bs_pointer_target *t)
{
    const bs_screen_model *m = bs_core_model(core);
    if (t->section == BS_TARGET_RAIL) {
        if (!m->overlay.active && bs_rail_activate(core, bs_core_rail(core), t->item))
            bs_core_model_changed(core);
        return;
    }
    if (target_present(t)) {
        if (bs_core_focus(core, t))
            tap(core, BS_ACTION_SELECT);
        return;
    }
    /* Nothing under the pointer: on the film, a click is OK (pause and the
     * overlay); anywhere else it does nothing. */
    bs_screen *top = bs_core_top_screen(core);
    if (top && top->kind == BS_SCREEN_playback)
        tap(core, BS_ACTION_SELECT);
}

/* Which way a wheel notch moves focus in a section of this kind. Up and
 * down the wheel go between Home's rows like Up and Down (ticket 46), and
 * along the Season tabs. */
static bs_action wheel_action(bs_section_kind kind, bool rail, bool vertical, int dir)
{
    bool across = !rail && kind == BS_SECTION_TABS;
    if (vertical && !across)
        return dir > 0 ? BS_ACTION_UP : BS_ACTION_DOWN;
    if (vertical)
        return dir > 0 ? BS_ACTION_LEFT : BS_ACTION_RIGHT;
    return dir > 0 ? BS_ACTION_RIGHT : BS_ACTION_LEFT;
}

/* Adds a delta to the notches owed and takes the whole ones. Turning back
 * drops what was owed the other way, so the first step either way takes a
 * whole notch of travel. */
static int notches(double *rest, float delta)
{
    if (delta == 0)
        return 0;
    if ((delta > 0) != (*rest > 0))
        *rest = 0;
    *rest += delta;
    if (*rest > MAX_WHEEL_STEPS)
        *rest = MAX_WHEEL_STEPS;
    if (*rest < -MAX_WHEEL_STEPS)
        *rest = -MAX_WHEEL_STEPS;
    int n = (int)(*rest + (*rest > 0 ? WHEEL_SLACK : -WHEEL_SLACK));
    *rest -= n;
    return n;
}

static bs_focus layer_focus(const bs_screen_model *m) { return m->overlay.active ? m->overlay.focus : m->focus; }

/* Whether nothing but the wheel has moved focus or the screens since its
 * last notch (any other input, or the pointer moving, ends the gesture). */
static bool gesture_holds(bs_core *core, const bs_wheel_gesture *g, const bs_screen_model *m)
{
    if (!g->on || !bs_core_top_screen(core))
        return false;
    bs_focus f = layer_focus(m);
    return g->top == bs_core_top_kind(core) && g->depth == bs_core_screen_depth(core) &&
           g->overlay == m->overlay.active && g->rail == m->rail.focused && g->rail_entry == m->rail.focus_entry &&
           g->focus.section == f.section && g->focus.item == f.item;
}

static void gesture_note(bs_core *core, bs_wheel_gesture *g, bs_section_kind kind)
{
    const bs_screen_model *m = bs_core_model(core);
    g->on = bs_core_top_screen(core) != NULL;
    if (!g->on)
        return;
    g->kind = kind;
    g->top = bs_core_top_kind(core);
    g->depth = bs_core_screen_depth(core);
    g->overlay = m->overlay.active;
    g->rail = m->rail.focused;
    g->rail_entry = m->rail.focus_entry;
    g->focus = layer_focus(m);
}

/* Whether focus is still in a section of `kind` on the same layer. */
static bool stays_in(const bs_screen_model *m, bool overlay, bs_section_kind kind)
{
    if (m->rail.focused || m->overlay.active != overlay)
        return false;
    bs_focus f = layer_focus(m);
    const bs_model_section *sections = overlay ? m->overlay.sections : m->sections;
    size_t count = overlay ? m->overlay.section_count : m->section_count;
    return f.section >= 0 && (size_t)f.section < count && sections[f.section].kind == kind;
}

/* A notch at a time, but focus stays in sections of `kind`, what the wheel
 * scrolls: a notch that takes it out (Up from a grid's top row to its
 * header, from the first Episode to the tabs, from the results to the
 * keyboard; Left from a row's first card to the rail) is undone and the
 * rest dropped, so the wheel stops at the first and last rows both ways
 * (ticket 46). The rail's entries just step. */
static void steps(bs_core *core, bs_action action, int n, bs_section_kind kind, bool rail)
{
    if (n < 0)
        n = -n;
    if (n > MAX_WHEEL_STEPS)
        n = MAX_WHEEL_STEPS;
    for (int i = 0; i < n; i++) {
        const bs_screen_model *m = bs_core_model(core);
        bool overlay = m->overlay.active;
        bs_focus before = layer_focus(m);
        size_t depth = bs_core_screen_depth(core);
        tap(core, action);
        if (rail)
            continue;
        m = bs_core_model(core);
        if (stays_in(m, overlay, kind))
            continue;
        if (bs_core_screen_depth(core) == depth && m->overlay.active == overlay)
            bs_core_focus(core, &(bs_pointer_target){.overlay = overlay, .section = before.section, .item = before.item});
        break;
    }
}

/* The kind of the focused section on a target's layer, or -1. */
static int focused_kind(const bs_screen_model *m, const bs_pointer_target *t)
{
    bs_focus f = t->overlay ? m->overlay.focus : m->focus;
    const bs_model_section *sections = t->overlay ? m->overlay.sections : m->sections;
    size_t count = t->overlay ? m->overlay.section_count : m->section_count;
    return f.section >= 0 && (size_t)f.section < count ? (int)sections[f.section].kind : -1;
}

/* The wheel scrolls what is under the pointer: focus goes there first if it
 * is in another kind of section (the letter strip beside a grid, the
 * Episodes under the tabs, or from the rail), then moves a notch at a time
 * from where it is. Focus doesn't jump between sections of the same kind
 * (Home's rows), and while the pointer stays still a gesture carries on
 * from where its last notch left focus, whatever has slid under the
 * pointer since (ticket 46: rows slide up under a still pointer, so
 * following it only ever went down). */
static void wheel(bs_core *core, const bs_raw_mouse *e)
{
    const bs_pointer_target *t = &e->target;
    const bs_screen_model *m = bs_core_model(core);
    bs_wheel_gesture *g = bs_core_wheel_gesture(core);
    bool going = gesture_holds(core, g, m);
    bool rail = t->section == BS_TARGET_RAIL;
    bs_section_kind kind = BS_SECTION_GRID;
    if (rail) {
        if (!m->rail.focused && !bs_core_focus(core, t))
            return;
        going = going && g->rail;
    } else {
        const bs_model_section *s = target_section(m, t);
        if (going && !g->rail && (!s || s->kind == g->kind)) {
            kind = g->kind; /* over nothing now, or more of the same: carry on */
        } else {
            going = false;
            if (!s)
                return;
            kind = s->kind;
            bs_focus f = t->overlay ? m->overlay.focus : m->focus;
            bool jump = m->rail.focused || (f.section != t->section && focused_kind(m, t) != (int)s->kind);
            if (jump && !bs_core_focus(core, t))
                return;
        }
    }
    if (!going)
        g->rest_x = g->rest_y = 0;
    int ny = notches(&g->rest_y, e->wheel_y), nx = notches(&g->rest_x, e->wheel_x);
    if (ny)
        steps(core, wheel_action(kind, rail, true, ny), ny, kind, rail);
    if (nx)
        steps(core, wheel_action(kind, rail, false, nx), nx, kind, rail);
    gesture_note(core, g, kind);
}

/* A move (Windows ticket 47): in a row's edge zone the edge scroll takes
 * it (focus stays put until the dwell has passed); anywhere else focus
 * follows the pointer, and the row doesn't slide for it. */
static void moved(bs_core *core, const bs_raw_mouse *e)
{
    bs_edge_scroll *edge = bs_core_edge_scroll(core);
    const bs_ports *ports = bs_core_ports(core);
    if (bs_edge_scroll_on_move(edge, &e->edge, ports->clock->monotonic_ms(ports->clock->self)))
        return;
    if (target_present(&e->target) && bs_core_focus(core, &e->target) && !edge->pointer_focus) {
        edge->pointer_focus = true;
        bs_core_model_changed(core);
    }
}

void bs_core_on_mouse(bs_core *core, const bs_raw_mouse *event)
{
    if (event->kind != BS_MOUSE_MOVED)
        bs_edge_scroll_stop(bs_core_edge_scroll(core), false); /* a click, the wheel: stop (ticket 47) */
    /* The keys overlay (ticket 36): any click closes it, without acting
     * beneath; the wheel keeps it up, a move does nothing. */
    if (bs_core_help_shown(core)) {
        if (event->kind != BS_MOUSE_MOVED)
            bs_core_help_input(core, event->kind != BS_MOUSE_WHEEL);
        return;
    }
    if (event->kind != BS_MOUSE_WHEEL)
        bs_core_wheel_gesture(core)->on = false; /* the pointer moved or clicked: a new gesture */
    switch (event->kind) {
    case BS_MOUSE_MOVED:
        moved(core, event);
        break;
    case BS_MOUSE_CLICK:
        click(core, &event->target);
        break;
    case BS_MOUSE_RIGHT:
        if (event->target.section >= 0) /* the Menu is for an item; the rail has none */
            bs_core_focus(core, &event->target);
        tap(core, BS_ACTION_MENU);
        break;
    case BS_MOUSE_BACK:
        tap(core, BS_ACTION_BACK);
        break;
    case BS_MOUSE_WHEEL:
        wheel(core, event);
        break;
    }
}
