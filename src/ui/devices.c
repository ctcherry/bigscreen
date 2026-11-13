/* The pads and the mouse in the loop; see devices.h. */
#include "ui/devices.h"

#include <stdlib.h>

#include "core/log.h"
#include "core/util.h"
#include "ui/grid_layout.h"
#include "ui/hit.h"
#include "ui/mono.h"
#include "ui/pad_poll_rules.h"
#include "ui/pad_watcher.h"

#define MAX_OPEN_PADS 16

typedef struct open_pad {
    SDL_JoystickID id;
    SDL_Gamepad *pad;
    bool watched; /* the watcher wakes us for it; else we poll */
} open_pad;

struct bs_devices {
    SDL_Window *window;
    bool pads_on;
    bs_pad_watcher *watcher;
    open_pad pads[MAX_OPEN_PADS];
    int pad_count;
    int unwatched;          /* open pads the watcher can't see */
    bs_pad_poll poll;       /* when to update the pads (pad_poll_rules.h) */
    bool pointer_shown;
    double pointer_moved_ms;
};

bs_devices *bs_devices_start(SDL_Window *window, bool pads)
{
    bs_devices *d = bs_xcalloc(1, sizeof *d);
    d->window = window;
    bs_pad_poll_init(&d->poll);
    if (pads)
        bs_devices_enable_pads(d);
    SDL_HideCursor(); /* until the mouse moves */
    return d;
}

void bs_devices_enable_pads(bs_devices *d)
{
    if (!d || d->pads_on)
        return;
    d->pads_on = true;
    d->watcher = bs_pad_watcher_start();
    SDL_UpdateJoysticks(); /* the pads already plugged in arrive as ADDED events */
}

void bs_devices_stop(bs_devices *d)
{
    if (!d)
        return;
    bs_pad_watcher_stop(d->watcher);
    for (int i = 0; i < d->pad_count; i++)
        SDL_CloseGamepad(d->pads[i].pad);
    SDL_ShowCursor();
    free(d);
}

/* ---- Pads ------------------------------------------------------------------------------------- */

static int pad_button(Uint8 b)
{
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return BS_PAD_A;
    case SDL_GAMEPAD_BUTTON_EAST:
        return BS_PAD_B;
    case SDL_GAMEPAD_BUTTON_WEST:
        return BS_PAD_X;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return BS_PAD_Y;
    case SDL_GAMEPAD_BUTTON_BACK:
        return BS_PAD_VIEW;
    case SDL_GAMEPAD_BUTTON_START:
        return BS_PAD_START;
    case SDL_GAMEPAD_BUTTON_GUIDE:
        return BS_PAD_GUIDE;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        return BS_PAD_L3;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
        return BS_PAD_R3;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return BS_PAD_LB;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return BS_PAD_RB;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return BS_PAD_DPAD_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return BS_PAD_DPAD_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return BS_PAD_DPAD_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return BS_PAD_DPAD_RIGHT;
    default:
        return BS_PAD_OTHER;
    }
}

static int pad_axis(Uint8 a)
{
    switch (a) {
    case SDL_GAMEPAD_AXIS_LEFTX:
        return BS_PAD_LEFT_X;
    case SDL_GAMEPAD_AXIS_LEFTY:
        return BS_PAD_LEFT_Y;
    case SDL_GAMEPAD_AXIS_RIGHTX:
        return BS_PAD_RIGHT_X;
    case SDL_GAMEPAD_AXIS_RIGHTY:
        return BS_PAD_RIGHT_Y;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        return BS_PAD_LT;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        return BS_PAD_RT;
    default:
        return -1;
    }
}

static void pad_added(bs_devices *d, SDL_JoystickID id)
{
    for (int i = 0; i < d->pad_count; i++)
        if (d->pads[i].id == id)
            return;
    if (d->pad_count == MAX_OPEN_PADS)
        return;
    SDL_Gamepad *pad = SDL_OpenGamepad(id);
    if (!pad) {
        BS_LOG_W("ui", "couldn't open pad %u: %s", (unsigned)id, SDL_GetError());
        return;
    }
    const char *path = SDL_GetJoystickPathForID(id);
    bool watched = bs_pad_watcher_add(d->watcher, id, path);
    d->pads[d->pad_count++] = (open_pad){id, pad, watched};
    BS_LOG_I("ui", "pad %u connected: %s (%s)", (unsigned)id, SDL_GetGamepadName(pad) ? SDL_GetGamepadName(pad) : "?",
             path ? path : "no device path");
    if (!watched) {
        d->unwatched++; /* the next pass polls it at once */
        BS_LOG_I("ui", "pad %u %s: polling every %d ms while it is connected", (unsigned)id,
                 bs_pad_watcher_unwatched_why(), BS_PAD_POLL_MS);
    }
}

static void pad_removed(bs_devices *d, bs_core *core, SDL_JoystickID id)
{
    for (int i = 0; i < d->pad_count; i++) {
        if (d->pads[i].id != id)
            continue;
        if (!d->pads[i].watched)
            d->unwatched--;
        bs_pad_watcher_remove(d->watcher, id);
        SDL_CloseGamepad(d->pads[i].pad);
        d->pads[i] = d->pads[--d->pad_count];
        BS_LOG_I("ui", "pad %u disconnected", (unsigned)id);
        break;
    }
    if (core)
        bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_REMOVED, .pad = id});
}

/* ---- The pointer -------------------------------------------------------------------------------- */

static void show_pointer(bs_devices *d, double now)
{
    d->pointer_moved_ms = now;
    if (!d->pointer_shown) {
        SDL_ShowCursor();
        d->pointer_shown = true;
    }
}

static void hide_pointer(bs_devices *d)
{
    if (d->pointer_shown) {
        SDL_HideCursor();
        d->pointer_shown = false;
    }
}

void bs_devices_other_input(bs_devices *d) { hide_pointer(d); }

/* What is under a point in window coordinates. */
static bs_pointer_target under(bs_devices *d, bs_core *core, float wx, float wy, int fb_w, int fb_h)
{
    float density = SDL_GetWindowPixelDensity(d->window);
    if (density <= 0)
        density = 1;
    float x, y;
    bs_view_to_canvas(bs_view_fit(fb_w, fb_h), wx * density, wy * density, &x, &y);
    const bs_screen_model *m = bs_core_model(core);
    return bs_hits_find(x, y, m->overlay.active, m->revision);
}

static void mouse(bs_core *core, bs_mouse_kind kind, bs_pointer_target t, float wx, float wy)
{
    if (kind != BS_MOUSE_MOVED)
        BS_LOG_D("ui", "mouse %d on %s%d/%d (wheel %g,%g)", (int)kind, t.overlay ? "overlay " : "", t.section, t.item,
                 (double)wx, (double)wy);
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = kind, .target = t, .wheel_x = wx, .wheel_y = wy});
}

/* A move: what is under the pointer, and the row edge zone it is in, if
 * any (Windows ticket 47). */
static void moved(bs_devices *d, bs_core *core, float wx, float wy, int fb_w, int fb_h)
{
    float density = SDL_GetWindowPixelDensity(d->window);
    if (density <= 0)
        density = 1;
    float x, y;
    bs_view_to_canvas(bs_view_fit(fb_w, fb_h), wx * density, wy * density, &x, &y);
    const bs_screen_model *m = bs_core_model(core);
    bool overlay = m->overlay.active;
    bs_core_on_mouse(core, &(bs_raw_mouse){.kind = BS_MOUSE_MOVED, .target = bs_hits_find(x, y, overlay, m->revision),
                                           .edge = bs_hits_find_edge(x, y, overlay, m->revision)});
}

/* ---- Events --------------------------------------------------------------------------------------- */

bool bs_devices_on_event(bs_devices *d, bs_core *core, const SDL_Event *e, int fb_w, int fb_h, double now)
{
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        pad_added(d, e->gdevice.which);
        return true;
    case SDL_EVENT_GAMEPAD_REMOVED:
        pad_removed(d, core, e->gdevice.which);
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        hide_pointer(d);
        if (core)
            bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = e->gbutton.which,
                                               .control = pad_button(e->gbutton.button), .down = e->gbutton.down});
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        int axis = pad_axis(e->gaxis.axis);
        if (axis >= 0 && core)
            bs_core_on_pad(core, &(bs_raw_pad){.kind = BS_RAW_PAD_AXIS, .pad = e->gaxis.which, .control = axis,
                                               .value = e->gaxis.value});
        return true;
    }
    case SDL_EVENT_MOUSE_MOTION:
        /* Only the mouse itself moving counts (not a window appearing under a still pointer). */
        if (e->motion.xrel == 0 && e->motion.yrel == 0)
            return true;
        show_pointer(d, now);
        if (core)
            moved(d, core, e->motion.x, e->motion.y, fb_w, fb_h);
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        show_pointer(d, now);
        if (!core)
            return true;
        bs_pointer_target t = under(d, core, e->button.x, e->button.y, fb_w, fb_h);
        if (e->button.button == SDL_BUTTON_LEFT)
            mouse(core, BS_MOUSE_CLICK, t, 0, 0);
        else if (e->button.button == SDL_BUTTON_RIGHT)
            mouse(core, BS_MOUSE_RIGHT, t, 0, 0);
        else if (e->button.button == SDL_BUTTON_X1)
            mouse(core, BS_MOUSE_BACK, t, 0, 0);
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return true;
    case SDL_EVENT_MOUSE_WHEEL: {
        show_pointer(d, now);
        /* The raw deltas, fractions and all: the core adds them up to whole
         * notches (ticket 46; SDL's integer_x/y carry them across gestures). */
        float x = e->wheel.x, y = e->wheel.y;
        if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
            x = -x;
            y = -y;
        }
        if (core && (x != 0 || y != 0))
            mouse(core, BS_MOUSE_WHEEL, under(d, core, e->wheel.mouse_x, e->wheel.mouse_y, fb_w, fb_h), x, y);
        return true;
    }
    default:
        return false;
    }
}

void bs_devices_on_wake(bs_devices *d, double now)
{
    if (!d->pads_on)
        return;
    bool hot = bs_pad_watcher_take_hotplug(d->watcher);
    if (bs_pad_watcher_take_input(d->watcher) || hot)
        SDL_UpdateJoysticks();
    if (hot) {
        int count;
        const double *delays = bs_pad_watcher_recheck_ms(&count);
        bs_pad_poll_hotplug(&d->poll, now, delays, count);
    }
}

static bs_pad_poll_in poll_in(const bs_devices *d, bool drawing, double now)
{
    return (bs_pad_poll_in){.pads_on = d->pads_on,
                            .drawing = drawing,
                            .hotplug_source = bs_pad_watcher_hotplug_watched(d->watcher),
                            .open = d->pad_count,
                            .unwatched = d->unwatched,
                            .now_ms = now};
}

void bs_devices_pass(bs_devices *d, bool drawing, bool playback, double now)
{
    bs_pad_poll_in in = poll_in(d, drawing, now);
    if (bs_pad_poll_pass(&d->poll, &in))
        SDL_UpdateJoysticks();
    if (d->pointer_shown &&
        now - d->pointer_moved_ms >= (playback ? BS_POINTER_HIDE_PLAYBACK_MS : BS_POINTER_HIDE_MS))
        hide_pointer(d);
}

static double earliest(double a, double b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

double bs_devices_next_ms(const bs_devices *d, bool playback)
{
    bs_pad_poll_in in = poll_in(d, false, bs_mono_ms()); /* drawing doesn't move the pads' wake */
    double next = bs_pad_poll_next_ms(&d->poll, &in);
    if (d->pointer_shown)
        next = earliest(next, d->pointer_moved_ms + (playback ? BS_POINTER_HIDE_PLAYBACK_MS : BS_POINTER_HIDE_MS));
    return next;
}
