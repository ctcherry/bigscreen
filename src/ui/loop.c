/* The Platform Loop; see ui.h. */
#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <locale.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/display_port.h"
#include "platform/switches.h"
#include "ui/dev_aids.h"
#include "ui/devices.h"
#include "ui/display_follow.h"
#include "ui/display_target.h"
#include "ui/gfx.h"
#include "ui/bench.h"
#include "ui/bench_os.h"
#include "ui/cold_start.h"
#include "ui/core_calls.h"
#include "ui/keep_awake.h"
#include "ui/keep_awake_os.h"
#include "ui/keys.h"
#include "ui/loop_rules.h"
#include "ui/loop_slow.h"
#include "ui/mono.h"
#include "ui/pace_rules.h"
#include "ui/pacer.h"
#include "ui/raise.h"
#include "ui/player_mpv.h"
#include "ui/renderer.h"
#include "ui/screenshot.h"
#include "ui/hdr_compose.h"
#include "ui/ui.h"
#include "ui/visibility.h"
#include "ui/window_mode.h"
#include "ui/window_os.h"
#include "ui/workers.h"

static atomic_uint wake_type;    /* 0 until registered */
static atomic_bool wake_pending; /* coalesces bs_ui_wake bursts */
static atomic_uint wake_reasons; /* BS_WAKE_* since the loop last took them */

void bs_ui_wake(unsigned reasons)
{
    /* Before the flag: a wake already in flight takes it. */
    atomic_fetch_or(&wake_reasons, reasons);
    Uint32 type = atomic_load(&wake_type);
    if (!type || atomic_exchange(&wake_pending, true))
        return;
    SDL_Event e;
    SDL_zero(e);
    e.type = type;
    if (!SDL_PushEvent(&e))
        atomic_store(&wake_pending, false);
}

typedef enum dev_phase {
    DEV_OFF,          /* no dev aids asked for, or the actions are all sent */
    DEV_WAIT_SETTLE,  /* waiting for the first settled frame */
    DEV_SENDING,      /* sending the actions, paused at a "wait:<ms>" */
    DEV_WAIT_SHOT,    /* actions sent; waiting for the frame to shoot */
    DEV_FINISHING,    /* shot written; ending on a settled frame (dev_aids.h) */
} dev_phase;

typedef struct loop {
    bs_core *core;
    const bs_ui_options *opt;
    SDL_Window *window;
    bs_pacer *pacer;
    bs_renderer *renderer;
    int fb_w, fb_h;
    bool quit, dirty, stalled;
    bs_visibility vis;   /* SDL's window events and the OS's say (visibility.h) */
    bool hidden;         /* as of the last pass */
    bs_window_os *winos; /* the OS's minimised and display-off (window_os.h) */
    bool display_gone; /* the core counts the Display lost: hidden (ticket 17) */
    bs_display_follow follow; /* where the OS put the window meanwhile (ticket 18) */
    bs_window_mode mode;    /* fullscreen or a window, on top or not (window_mode.h) */
    bool fixed;             /* BIGSCREEN_WINDOW_SIZE: a fixed-size window when windowed */
    bool ontop_told;        /* "can't keep it on top" is in the log */
    bs_core *toggles_core;  /* the core whose fullscreen_toggles were last seen */
    bs_loop_told presenting; /* what the core was last told of the output (decision 9) */
    uint32_t toggles_seen;
    unsigned switches_seen; /* the Display adapter's applied switches and put-backs */
    bool text_input; /* SDL text input is on: the model's wants_text */
    long frames;
    dev_phase dev;
    double actions_at_ms;
    char *dev_actions;      /* the BIGSCREEN_ACTIONS still to send (tokenised in place) */
    char *dev_next;         /* where the next token starts in it */
    double dev_resume_ms;   /* DEV_SENDING: when the next token goes */
    long dev_rounds;        /* "repeat" tokens reached (a soak run) */
    double dev_show_ms;     /* "hide:<ms>": when the hidden window is shown again; 0 = not hidden */
    double shot_ms;         /* DEV_FINISHING: when the shot was written */
    bs_keep_awake held;     /* what is kept awake now (keep_awake.h) */
    bs_devices *devices;    /* pads, mouse, the pointer's hiding (devices.c) */
    int sub_pos;            /* mpv sub-pos as last set; 0 = not yet */
    bs_bench *bench;        /* --bench's hooks (bench.c); NULL otherwise */
    bool pads_later;        /* SDL_INIT_GAMEPAD waits for the first frame (O14) */
    bool mpv_preload;       /* libmpv is still to be opened ahead of the first Play (ticket 226) */
    bool targeted;          /* bs_ui_display_target has run (after the first frame, or before the first press) */
    double first_frame_ms;  /* when the first frame was swapped; 0 = not yet */
    bool cold_logged;       /* the cold start's stages are in the log */
    bool prewarm;           /* idle work ahead of need left (bs_renderer_prewarm) */
    bool first_shown;       /* bs_renderer_first_frame_shown called */
    double last_swap_ms;    /* the last swap; 0 = none */
    bool slept;             /* the loop slept since it (the next frame isn't back to back) */
    double paced_ms;        /* the sleep after the last swap while the swap doesn't wait (check_vsync_lie) */
    bs_pace_lie lie;        /* the swap not waiting for vsync (pace_rules.h) */
    bs_core_calls calls;    /* inside a call into the core, for the session's end (core_calls.h) */
    bs_loop_slow slow;      /* which section held the loop (loop_slow.h) */
    unsigned long wakes[11]; /* wakes per BS_WAKE_* bit, for the exit line */
    unsigned long art_frames; /* art wakes that asked for a frame */
    double inner_ms;        /* own time of the sections inside the current EVENTS or TICK */
    int switch_depth;       /* inside the Display backend's switch or put-back (ticket 228); nests */
    double switch_t0;       /* when the outermost one began */
    bool hdr_frames; /* the last frame went out as HDR10 (hdr_compose.h) */
} loop;

/* The loop while run() runs, for bs_ui_end_session (loop thread only). */
static loop *running;

/* A section of the pass took took_ms (loop_slow.h): logged when it held
 * the loop for 100 ms or more, at most once per section every 10 s. */
static void slow_feed(loop *L, bs_loop_section sec, double took, double now)
{
    bs_loop_slow_line line;
    if (!bs_loop_slow_feed(&L->slow, sec, took, now, &line))
        return;
    char text[256];
    bs_loop_slow_format(text, sizeof text, sec, took, &line);
    BS_LOG_W("ui", "%s", text);
}

/* A section that may run inside EVENTS or TICK (or alone), begun at t0;
 * a display switch inside it is charged to itself, not to it. */
static void sec_end(loop *L, bs_loop_section sec, double t0)
{
    double now = bs_mono_ms(), own = bs_loop_slow_own(&L->slow, t0, now);
    L->inner_ms += own;
    slow_feed(L, sec, own, now);
}

/* The Display adapter's bracket around a switch or put-back asked of the
 * backend (display_port.h, ticket 228): synchronous on Windows, so it is
 * named as itself, wherever it ran (the file-probe drain at Play's early
 * switch, SDL events at Stop's put-back). */
static void switch_enter(void *ctx)
{
    loop *L = ctx;
    if (L->switch_depth++ == 0)
        L->switch_t0 = bs_mono_ms();
}

static void switch_leave(void *ctx)
{
    loop *L = ctx;
    if (L->switch_depth <= 0 || --L->switch_depth > 0)
        return;
    double now = bs_mono_ms(), took = now - L->switch_t0;
    bs_loop_slow_nested(&L->slow, L->switch_t0, took);
    L->inner_ms += took;
    slow_feed(L, BS_SEC_DISPLAY_SWITCH, took, now);
}

/* EVENTS and TICK: their own time is what the sections inside them didn't
 * take, so a slow drain is named once, as itself. */
static double outer_begin(loop *L)
{
    L->inner_ms = 0;
    return bs_mono_ms();
}

static void outer_end(loop *L, bs_loop_section sec, double t0)
{
    double now = bs_mono_ms();
    slow_feed(L, sec, now - t0 - L->inner_ms, now);
}

/* Try again: the CLI starts over and hands back a new core. */
static void restart_core(loop *L)
{
    if (!L->opt->restart) {
        BS_LOG_W("ui", "Try again was chosen, but there is nothing to restart with");
        return;
    }
    BS_LOG_I("ui", "Try again: starting over");
    double t0 = bs_mono_ms();
    L->core = L->opt->restart(L->opt->restart_ctx, L->core);
    sec_end(L, BS_SEC_RESTART, t0);
    if (!L->core)
        L->quit = true;
    L->dirty = true;
}

/* Text input follows the model's wants_text (Search), so the on-screen
 * keyboard of a desktop never pops up elsewhere and letters reach the
 * key table as keys. */
static void sync_text_input(loop *L, const bs_screen_model *model)
{
    if (model->wants_text == L->text_input)
        return;
    L->text_input = model->wants_text;
    if (L->text_input)
        SDL_StartTextInput(L->window);
    else
        SDL_StopTextInput(L->window);
}

/* The window's styles, for the log lines that change them (Windows; ""
 * elsewhere). */
static const char *window_styles(loop *L, char *buf, size_t size)
{
    char styles[224];
    bs_window_os_describe(L->window, styles, sizeof styles);
    snprintf(buf, size, "%s%s", styles[0] ? ": " : "", styles);
    return buf;
}

static void set_on_top(loop *L, bool on)
{
    if (SDL_SetWindowAlwaysOnTop(L->window, on) || !on || L->ontop_told)
        return;
    /* Wayland: a client can't ask (KWin's window rules can). */
    L->ontop_told = true;
    BS_LOG_I("ui", "the window can't be kept on top here (%s): fullscreen covers the display all the same",
             SDL_GetError());
}

/* Out of fullscreen: a normal, decorated, resizable window at its last
 * place this session, else two thirds of the display's usable area. */
static void leave_fullscreen(loop *L)
{
    if (!SDL_SetWindowFullscreen(L->window, false))
        BS_LOG_W("ui", "couldn't leave fullscreen: %s", SDL_GetError());
    SDL_SetWindowBordered(L->window, true);
    SDL_SetWindowResizable(L->window, !L->fixed);
    SDL_Rect usable = {0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(L->window), &usable);
    bs_window_rect r = bs_window_mode_windowed_rect(&L->mode, (bs_window_rect){usable.x, usable.y, usable.w, usable.h});
    SDL_SetWindowSize(L->window, r.w, r.h);
    SDL_SetWindowPosition(L->window, r.x, r.y);
}

/* Carries out what window_mode.h asked, in its order. */
static void apply_window(loop *L, unsigned ops)
{
    if (ops & BS_WM_NOT_TOPMOST) {
        bs_window_os_step_back(L->window); /* below the focused window, first */
        set_on_top(L, false);
    }
    if (ops & BS_WM_LEAVE)
        leave_fullscreen(L);
    if (ops & BS_WM_TOPMOST)
        set_on_top(L, true);
    if ((ops & BS_WM_ENTER) && !SDL_SetWindowFullscreen(L->window, true))
        BS_LOG_W("ui", "couldn't make the window fullscreen: %s", SDL_GetError());
    if ((ops & BS_WM_RAISE) && !(SDL_GetWindowFlags(L->window) & SDL_WINDOW_INPUT_FOCUS))
        SDL_RaiseWindow(L->window);
    if (ops & (BS_WM_LEAVE | BS_WM_ENTER))
        L->dirty = true;
}

/* toggle_fullscreen presses the core took (the model's count moved). The
 * Display switch is left as it is: a film at 23.976 keeps its rate in a
 * window too. */
static void follow_toggles(loop *L, const bs_screen_model *m)
{
    if (L->core != L->toggles_core) { /* a new core counts from 0 */
        L->toggles_core = L->core;
        L->toggles_seen = m->fullscreen_toggles;
        return;
    }
    uint32_t n = m->fullscreen_toggles - L->toggles_seen;
    L->toggles_seen = m->fullscreen_toggles;
    if (!(n & 1))
        return; /* none, or an even number in one go */
    unsigned ops = bs_window_mode_toggle(&L->mode, L->text_input || SDL_TextInputActive(L->window));
    if (!ops)
        return;
    apply_window(L, ops);
    char buf[256];
    BS_LOG_I("ui", "toggle_fullscreen: %s%s", L->mode.fullscreen ? "fullscreen" : "a window",
             window_styles(L, buf, sizeof buf));
}

/* Is the window still fullscreen, as SDL and the OS see it? Put back what
 * was lost (window_mode.h), with what was wrong in the log: on winbox
 * a caption showed in fullscreen (ticket 34). */
static void check_fullscreen(loop *L, double now)
{
    while (bs_window_mode_check_due(&L->mode, now)) {
        SDL_WindowFlags flags = SDL_GetWindowFlags(L->window);
        char why[384] = "";
        bool intact = true; /* minimised by the Household: not ours to undo */
        if (!(flags & SDL_WINDOW_MINIMIZED) && !(flags & SDL_WINDOW_FULLSCREEN)) {
            intact = false;
            snprintf(why, sizeof why, "SDL says it isn't fullscreen");
        } else if (!(flags & SDL_WINDOW_MINIMIZED)) {
            intact = bs_window_os_fullscreen_intact(L->window, L->mode.topmost, why, sizeof why);
        }
        unsigned ops = bs_window_mode_checked(&L->mode, intact);
        if (!ops)
            continue;
        BS_LOG_W("ui", "the window isn't fullscreen any more at %.0f ms: %s; putting it back", now, why);
        apply_window(L, ops);
        char buf[256];
        BS_LOG_I("ui", "the window is fullscreen again%s", window_styles(L, buf, sizeof buf));
    }
}

/* SDL's window events that touch the window's mode (ticket 34). */
static void on_window_mode_event(loop *L, const SDL_Event *e)
{
    SDL_WindowFlags flags = SDL_GetWindowFlags(L->window);
    char buf[256];
    switch (e->type) {
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (e->type == SDL_EVENT_WINDOW_FOCUS_LOST)
            bs_core_release_keys(L->core); /* keys held now won't get their release (CS-15) */
        apply_window(L, bs_window_mode_focus(&L->mode, e->type == SDL_EVENT_WINDOW_FOCUS_GAINED));
        BS_LOG_D("ui", "focus %s%s", e->type == SDL_EVENT_WINDOW_FOCUS_GAINED ? "gained" : "lost",
                 window_styles(L, buf, sizeof buf));
        break;
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: {
        bool wanted = L->mode.fullscreen;
        unsigned ops = bs_window_mode_left(&L->mode, flags & SDL_WINDOW_FULLSCREEN, bs_mono_ms());
        if (ops & BS_WM_ENTER)
            BS_LOG_W("ui", "the window left fullscreen unasked at %.0f ms: putting it back", bs_mono_ms());
        else if (wanted && !L->mode.fullscreen)
            BS_LOG_I("ui", "the window left fullscreen unasked again: following it (a window now; F for fullscreen)");
        apply_window(L, ops);
        break;
    }
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
        if (!L->mode.fullscreen)
            BS_LOG_I("ui", "the window went fullscreen unasked: following it");
        apply_window(L, bs_window_mode_entered(&L->mode));
        break;
    default: /* moved or resized: remember a window's place */
        if (!(flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
            bs_window_rect r;
            SDL_GetWindowPosition(L->window, &r.x, &r.y);
            SDL_GetWindowSize(L->window, &r.w, &r.h);
            bs_window_mode_placed(&L->mode, r);
        }
        break;
    }
}

/* After anything was fed to the core: follow the model. */
static void after_input(loop *L)
{
    const bs_screen_model *m = bs_core_model(L->core);
    sync_text_input(L, m);
    follow_toggles(L, m);
    if (m->quit_requested)
        L->quit = true;
    else if (m->retry_requested)
        restart_core(L);
}

static void send_action(loop *L, bs_action a, bs_action_phase phase)
{
    if (!L->core)
        return;
    bs_core_on_action(L->core, &(bs_action_event){.action = a, .phase = phase});
    after_input(L);
}

/* Keeping awake (keep_awake.h): the screensaver, the display's and the
 * system's sleep, as `want` says. --bench logs it once each way. */
static void hold_awake(loop *L, bs_keep_awake want)
{
    if (bs_keep_awake_same(want, L->held))
        return;
    if (want.screensaver != L->held.screensaver) {
        if (want.screensaver ? SDL_DisableScreenSaver() : SDL_EnableScreenSaver())
            BS_LOG_D("ui", "screensaver %s", want.screensaver ? "inhibited" : "allowed again");
        else
            BS_LOG_W("ui", "couldn't %s the screensaver: %s", want.screensaver ? "inhibit" : "re-enable",
                     SDL_GetError());
        if (L->bench)
            BS_LOG_I("bench", "%s", want.screensaver
                                        ? "the screensaver and display and system sleep are held off for the whole run "
                                          "(the standby phase still turns the display off when asked)"
                                        : "the screensaver and sleep are allowed again");
    }
    /* The bench's standby phase lets go of the display alone (the
     * screensaver hold stays), and takes it again. */
    if (L->bench && want.screensaver && L->held.screensaver && want.display != L->held.display)
        BS_LOG_I("bench", "%s", want.display ? "display hold taken again"
                                             : "display hold released for the standby display-off");
    bs_ui_keep_awake_os(want); /* after SDL's, which it replaces on Windows */
    L->held = want;            /* either way, don't retry every frame */
}

/* Playback: the screensaver and lock are inhibited for the whole session,
 * and --bench for its whole run (SDL_HINT_VIDEO_ALLOW_SCREENSAVER lets the
 * TV sleep the rest of the time); on Windows the system is held awake too
 * (keep_awake_os.h). The pointer follows devices.c's one rule (1 s still
 * in playback). */
static void follow_playback(loop *L, const bs_screen_model *model)
{
    hold_awake(L, bs_keep_awake_want(model->playback.phase != BS_PLAYBACK_OFF, L->bench != NULL,
                                     bs_bench_display_off(L->bench)));
    /* Subtitles move up out of the overlay's way, and a little for the
     * mini bar. */
    int sub_pos = model->playback.overlay ? 68 : model->playback.mini_bar ? 80 : 100;
    if (L->opt->player && sub_pos != L->sub_pos) {
        bs_mpv_player_set_subtitle_pos(L->opt->player, sub_pos);
        L->sub_pos = sub_pos;
    }
}

/* SDL's display events (ticket 18): logged with the loop's time (the
 * hardware checklist times hotplug blips from them, beside the core's
 * "Display gone/back" lines), and handed to the Display adapter, which on
 * Windows reads its Displays again and queues any gone or back by name for
 * the drain. */
static void on_display_event(loop *L, const SDL_Event *e)
{
    SDL_DisplayID id = e->display.displayID;
    if (e->type == SDL_EVENT_DISPLAY_ADDED) {
        const char *name = SDL_GetDisplayName(id);
        BS_LOG_I("ui", "display %u added (%s) at %.0f ms", (unsigned)id, name ? name : "no name", bs_mono_ms());
        bs_display_follow_added(&L->follow);
        L->dirty = true;
    } else if (e->type == SDL_EVENT_DISPLAY_REMOVED) {
        /* SDL has already forgotten its name. */
        BS_LOG_I("ui", "display %u removed at %.0f ms", (unsigned)id, bs_mono_ms());
        bs_display_follow_removed(&L->follow);
    } else {
        BS_LOG_D("ui", "display %u changed (SDL event 0x%x) at %.0f ms", (unsigned)id, (unsigned)e->type,
                 bs_mono_ms());
    }
    bs_display_adapter_displays_changed(L->opt->display);
    bs_window_mode_display_changed(&L->mode, bs_mono_ms()); /* still fullscreen? (ticket 34) */
}

/* Tells the Display Mode Switcher which Display the window is on. At
 * start-up it waits for the first frame, since on Windows it reads the
 * Displays several times (~100 ms on winbox, ticket 32), but never
 * past the first press: it must come before any switch. */
static void target_display(loop *L)
{
    L->targeted = true;
    bs_ui_display_target(L->window, L->opt->display);
}

/* The OS moved the window to another display (spec item 14: follow the
 * OS, never move it back). Fullscreen is put back only if it was lost
 * (the check, window_mode.h). */
static void on_window_display_changed(loop *L)
{
    SDL_DisplayID id = SDL_GetDisplayForWindow(L->window);
    const char *name = id ? SDL_GetDisplayName(id) : NULL;
    BS_LOG_I("ui", "the window is now on display %u (%s) at %.0f ms", (unsigned)id, name ? name : "none",
             bs_mono_ms());
    bs_display_follow_moved(&L->follow, id != 0);
    target_display(L); /* the Display to switch moves with it */
    bs_window_mode_display_changed(&L->mode, bs_mono_ms());
    check_fullscreen(L, bs_mono_ms());
    L->dirty = true;
}

static void stop_for_closing(loop *L);

/* Around the loop's calls into the core (core_calls.h): a session's end
 * that came meanwhile (WM_ENDSESSION, taken inside the call) closes the
 * session once the outermost call has returned. */
static void core_enter(loop *L) { bs_core_calls_enter(&L->calls); }

static void core_leave(loop *L)
{
    if (!bs_core_calls_leave(&L->calls))
        return;
    BS_LOG_I("ui", "the session is ending: the core's call returned, stopping as the window closes");
    stop_for_closing(L);
    L->quit = true;
}

static void handle_event_in_core(loop *L, const SDL_Event *e);

/* Every event may feed the core (input, the workers' drains on a wake). */
static void handle_event(loop *L, const SDL_Event *e)
{
    core_enter(L);
    handle_event_in_core(L, e);
    core_leave(L);
}

static void handle_event_in_core(loop *L, const SDL_Event *e)
{
    /* A press before the first frame could start a Play (and a switch). */
    if (!L->targeted && (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
                         e->type == SDL_EVENT_JOYSTICK_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_DOWN))
        target_display(L);
    /* Pads and the mouse (ticket 23). */
    if (L->devices && bs_devices_on_event(L->devices, L->core, e, L->fb_w, L->fb_h, bs_mono_ms())) {
        if (L->core)
            after_input(L);
        return;
    }
    switch (e->type) {
    case SDL_EVENT_QUIT:
        L->quit = true;
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        /* The core's Input Mapper turns raw keys into Actions (bindings,
         * repeat, long-press). It ignores OS key repeat, except Search's
         * Backspace (Windows ticket 54), so repeats go in marked. */
        if (L->devices)
            bs_devices_other_input(L->devices); /* the pointer goes at once */
        if (!L->core)
            break;
        sync_text_input(L, bs_core_model(L->core));
        bs_raw_key key = bs_keys_raw(&e->key);
        bs_core_on_key(L->core, &key);
        after_input(L);
        break;
    }
    case SDL_EVENT_TEXT_INPUT:
        if (L->devices)
            bs_devices_other_input(L->devices);
        if (L->core)
            bs_core_on_text(L->core, e->text.text);
        L->dirty = true;
        break;
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_OCCLUDED:
        if (!L->vis.event_hidden)
            BS_LOG_D("ui", "window hidden: not drawing");
        bs_visibility_event(&L->vis, false);
        break;
    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
        bs_visibility_event(&L->vis, true);
        L->dirty = true;
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        SDL_GetWindowSizeInPixels(L->window, &L->fb_w, &L->fb_h);
        L->dirty = true;
        break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        on_window_display_changed(L);
        break;
    case SDL_EVENT_WINDOW_HDR_STATE_CHANGED:
        /* Plasma's HDR switch for the window's output (.scratch/hdr-output). */
        if (L->opt->player)
            bs_mpv_player_desktop_hdr_changed(L->opt->player);
        L->dirty = true;
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
    case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_RESIZED:
        on_window_mode_event(L, e);
        break;
    default:
        if (e->type >= SDL_EVENT_DISPLAY_FIRST && e->type <= SDL_EVENT_DISPLAY_LAST) {
            on_display_event(L, e);
            break;
        }
        if (e->type == atomic_load(&wake_type)) {
            /* The flag first: a bit set after the exchange pushes a new
             * event. At worst a wake comes with no bits and does nothing. */
            atomic_store(&wake_pending, false);
            unsigned reasons = atomic_exchange(&wake_reasons, 0);
            for (int b = 0; b < 11; b++)
                L->wakes[b] += (reasons >> b) & 1u;
            /* A wake never draws by itself (ADR 0004): only a drain that
             * says so does; the revision, the video frame, the window's
             * state, poll_core and quit are read every pass. */
            /* The pad watcher: SDL_UpdateJoysticks queues the pads' events. */
            if (L->devices && (reasons & BS_WAKE_PADS)) {
                double tp = bs_mono_ms();
                bs_devices_on_wake(L->devices, tp);
                sec_end(L, BS_SEC_PADS, tp);
            }
            /* On wake: drain the workers' queues into the core and the
             * renderer (workers.c), each timed apart. */
            double t0 = L->bench ? bs_mono_ms() : 0;
            static const struct {
                unsigned source;
                bs_loop_section sec;
            } drains[] = {
                {BS_WAKE_HTTP, BS_SEC_DRAIN_HTTP},       {BS_WAKE_FS, BS_SEC_DRAIN_FS},
                {BS_WAKE_ART, BS_SEC_DRAIN_ART},         {BS_WAKE_PLAYER, BS_SEC_DRAIN_PLAYER},
                {BS_WAKE_DISPLAY, BS_SEC_DRAIN_DISPLAY},
            };
            for (size_t i = 0; L->core && i < sizeof drains / sizeof drains[0]; i++) {
                if (!(reasons & drains[i].source))
                    continue;
                double td = bs_mono_ms();
                bool frame = bs_workers_drain(L->core, L->renderer, L->opt, drains[i].source);
                sec_end(L, drains[i].sec, td);
                if (frame)
                    L->dirty = true;
                if (frame && drains[i].source == BS_WAKE_ART)
                    L->art_frames++;
            }
            if (reasons & BS_WAKE_RAISE) {
                double tr = bs_mono_ms();
                bs_ui_raise_take(L->window); /* a second launch */
                sec_end(L, BS_SEC_RAISE, tr);
            }
            /* A switch or put-back applied: is the window still
             * fullscreen, now and after the re-lock? (ticket 34) */
            unsigned switches = (reasons & BS_WAKE_DISPLAY) ? bs_display_adapter_applied(L->opt->display)
                                                            : L->switches_seen;
            if (switches != L->switches_seen) {
                L->switches_seen = switches;
                bs_window_mode_display_changed(&L->mode, bs_mono_ms());
            }
            if (L->bench)
                bs_bench_wake(L->bench, t0, bs_mono_ms());
        }
        break;
    }
}

/* A synthetic key event through the Input Mapper; false for an unknown name. */
static bool dev_key(loop *L, const char *name, bool down)
{
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.key = SDL_GetKeyFromName(name);
    e.key.down = down;
    e.key.raw = 0;
    if (e.key.key == SDLK_UNKNOWN)
        return false;
    handle_event(L, &e);
    return true;
}

/* A canvas point in the window's coordinates (what SDL's mouse events carry). */
static void dev_window_point(const loop *L, float cx, float cy, float *wx, float *wy)
{
    bs_view v = bs_view_fit(L->fb_w, L->fb_h);
    float density = SDL_GetWindowPixelDensity(L->window);
    if (density <= 0)
        density = 1;
    *wx = (cx * v.scale + v.off_x) / density;
    *wy = (cy * v.scale + v.off_y) / density;
}

/* The pointer's dev tokens (ticket 63): "move:<x>:<y>" moves it to a canvas
 * point, "wheel:<notches>:<x>:<y>" turns the wheel there (positive is up,
 * fractions allowed), and "click:<x>:<y>" presses and releases the left
 * button there (BT-5's smoke run), as the mouse's own events would. */
static bool dev_pointer(loop *L, const char *tok)
{
    float a = 0, x = 0, y = 0, wx, wy;
    SDL_Event e;
    SDL_zero(e);
    if (sscanf(tok, "move:%f:%f", &x, &y) == 2) {
        dev_window_point(L, x, y, &wx, &wy);
        e.type = SDL_EVENT_MOUSE_MOTION;
        e.motion.x = wx;
        e.motion.y = wy;
        e.motion.xrel = 1; /* the mouse itself moved */
    } else if (sscanf(tok, "wheel:%f:%f:%f", &a, &x, &y) == 3) {
        dev_window_point(L, x, y, &wx, &wy);
        e.type = SDL_EVENT_MOUSE_WHEEL;
        e.wheel.y = a;
        e.wheel.mouse_x = wx;
        e.wheel.mouse_y = wy;
        e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
    } else if (sscanf(tok, "click:%f:%f", &x, &y) == 2) {
        dev_window_point(L, x, y, &wx, &wy);
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.down = true;
        e.button.clicks = 1;
        e.button.x = wx;
        e.button.y = wy;
        handle_event(L, &e);
        e.type = SDL_EVENT_MOUSE_BUTTON_UP;
        e.button.down = false;
    } else {
        return false;
    }
    handle_event(L, &e);
    L->dirty = true;
    return true;
}

/* "size:<w>x<h>": the window's size in its own units (a windowed run). */
static bool dev_size(loop *L, const char *tok)
{
    int w = 0, h = 0;
    if (sscanf(tok, "size:%dx%d", &w, &h) != 2 || w <= 0 || h <= 0)
        return false;
    SDL_SetWindowSize(L->window, w, h);
    L->dirty = true;
    return true;
}

/* BIGSCREEN_ACTIONS tokens: "right" (an Action: press and release),
 * "hold:right" / "release:right" (one edge), "key:Down" (a key tapped
 * through the key table), "keydown:Right" / "keyup:Right", the pointer's
 * "move:<x>:<y>", "wheel:<notches>:<x>:<y>" and "click:<x>:<y>" (above),
 * "size:<w>x<h>", "hide:<ms>" (the window hidden, and shown again that
 * much later by run(): the output stops presenting, UL-3),
 * "wait:<ms>", which sends the rest that much later, and "repeat", which
 * starts the list over on the next frame (a soak run: tests/e2e/soak.sh).
 * Returns once every token is sent (true) or at a wait or repeat (false). */
static bool send_dev_actions(loop *L, double now)
{
    if (!L->dev_actions) {
        L->dev_actions = bs_xstrdup(L->opt->actions ? L->opt->actions : "");
        L->dev_next = L->dev_actions;
    }
    char *tok;
    while ((tok = bs_dev_next_token(&L->dev_next))) {
        bs_action a;
        bool ok = true;
        if (strncmp(tok, "wait:", 5) == 0) {
            L->dev_resume_ms = now + atof(tok + 5);
            return false;
        } else if (strcmp(tok, BS_DEV_REPEAT) == 0) {
            bs_dev_rewind(L->dev_actions, L->opt->actions, &L->dev_next);
            L->dev_resume_ms = now; /* a frame between rounds, never a busy loop */
            BS_LOG_I("ui", "BIGSCREEN_ACTIONS: round %ld done", ++L->dev_rounds);
            return false;
        } else if (strncmp(tok, "text:", 5) == 0) {
            /* "text:sta": typed text, as the text-input events would send it. */
            sync_text_input(L, bs_core_model(L->core));
            bs_core_on_text(L->core, tok + 5);
            L->dirty = true;
        } else if (strncmp(tok, "key:", 4) == 0) {
            ok = dev_key(L, tok + 4, true) && dev_key(L, tok + 4, false);
        } else if (strncmp(tok, "keydown:", 8) == 0) {
            ok = dev_key(L, tok + 8, true);
        } else if (strncmp(tok, "keyup:", 6) == 0) {
            ok = dev_key(L, tok + 6, false);
        } else if (strncmp(tok, "move:", 5) == 0 || strncmp(tok, "wheel:", 6) == 0 ||
                   strncmp(tok, "click:", 6) == 0) {
            ok = dev_pointer(L, tok);
        } else if (strncmp(tok, "size:", 5) == 0) {
            ok = dev_size(L, tok);
        } else if (strncmp(tok, "hide:", 5) == 0) {
            double ms = bs_dev_hide_ms(tok);
            if ((ok = ms > 0 && L->dev_show_ms <= 0)) {
                BS_LOG_I("ui", "BIGSCREEN_ACTIONS: the window hides for %.0f ms", ms);
                L->dev_show_ms = now + ms;
                SDL_HideWindow(L->window);
            }
        } else if (strncmp(tok, "hold:", 5) == 0 && bs_action_from_name(tok + 5, &a)) {
            send_action(L, a, BS_ACTION_PRESS);
        } else if (strncmp(tok, "release:", 8) == 0 && bs_action_from_name(tok + 8, &a)) {
            send_action(L, a, BS_ACTION_RELEASE);
        } else if (bs_action_from_name(tok, &a)) {
            send_action(L, a, BS_ACTION_PRESS);
            send_action(L, a, BS_ACTION_RELEASE);
        } else {
            ok = false;
        }
        if (!ok)
            BS_LOG_W("ui", "BIGSCREEN_ACTIONS: unknown action or key \"%s\"", tok);
    }
    return true;
}

/* After drawing a frame (before the swap): the dev aids. Returns true when
 * the loop should end once this frame is on screen: the screenshot is
 * written and the frame is settled (dev_aids.h: bs_dev_end_due); with
 * actions alone, the app keeps running once they are sent. */
static bool dev_after_draw(loop *L, double now, bool settled)
{
    if (L->dev == DEV_FINISHING)
        return bs_dev_end_due(L->shot_ms, now, settled);
    if (L->dev == DEV_WAIT_SETTLE && settled) {
        if (!L->opt->actions || !L->opt->actions[0]) {
            L->dev = DEV_WAIT_SHOT;
            L->actions_at_ms = now; /* the delay counts from here */
        } else {
            L->dev = DEV_SENDING;
            L->dev_resume_ms = now;
        }
    }
    if (L->dev == DEV_SENDING) {
        if (now < L->dev_resume_ms)
            return false;
        if (send_dev_actions(L, now)) {
            L->actions_at_ms = now;
            L->dev = L->opt->screenshot_path ? DEV_WAIT_SHOT : DEV_OFF;
        }
        return false; /* the actions' frames come next */
    }
    if (L->dev != DEV_WAIT_SHOT)
        return false;
    if (!bs_dev_shot_due(L->opt->screenshot_delay_ms, L->actions_at_ms, now, settled))
        return false;
    if (bs_screenshot_write(L->opt->screenshot_path, L->fb_w, L->fb_h))
        BS_LOG_I("ui", "screenshot written to %s (%dx%d)", L->opt->screenshot_path, L->fb_w, L->fb_h);
    else
        BS_LOG_E("ui", "couldn't write the screenshot %s", L->opt->screenshot_path);
    L->dev = DEV_FINISHING;
    L->shot_ms = now;
    return bs_dev_end_due(now, now, settled);
}

/* The screenshot dev aid's delayed shot: when it is due, or -1. */
static double dev_shot_due_ms(const loop *L)
{
    if (L->dev_show_ms > 0)
        return L->dev_show_ms; /* hidden: nothing draws, the script waits for it */
    if (L->dev == DEV_SENDING)
        return L->dev_resume_ms;
    if (L->dev == DEV_FINISHING)
        return L->shot_ms + BS_DEV_FINISH_MS;
    if (L->dev != DEV_WAIT_SHOT || L->opt->screenshot_delay_ms < 0 || L->actions_at_ms <= 0)
        return -1;
    return L->actions_at_ms + L->opt->screenshot_delay_ms;
}

/* A playback session is on: the pointer hides after 1 s. */
static bool playback_on(loop *L) { return L->core && bs_core_model(L->core)->playback.phase != BS_PLAYBACK_OFF; }

/* A real event (not the dev aids' synthetic ones): timed as SDL events,
 * less the sections that ran inside it. */
static void handle_timed(loop *L, const SDL_Event *e)
{
    double t0 = outer_begin(L);
    handle_event(L, e);
    outer_end(L, BS_SEC_EVENTS, t0);
}

/* Every event SDL has queued, until a quit. */
static void poll_events(loop *L)
{
    SDL_Event e;
    while (!L->quit && SDL_PollEvent(&e))
        handle_timed(L, &e);
}

/* Nothing to draw: wait for an event, until `wake` at the latest (-1: no
 * limit; a time already past: don't block), and handle it. */
static void sleep_until(loop *L, double now, double wake)
{
    if (L->bench)
        bs_bench_slept(L->bench);
    L->slept = true;
    SDL_Event e;
    bool got;
    if (wake < 0) {
        got = SDL_WaitEvent(&e);
    } else {
        double ms = wake - now;
        got = SDL_WaitEventTimeout(&e, ms <= 0 ? 0 : (Sint32)ceil(ms));
    }
    if (got)
        handle_timed(L, &e);
}

/* Whether the window can be seen: SDL's events, and on Windows the OS's
 * minimised state and the display's power (visibility.h). Seen again:
 * draw. */
static bool window_hidden(loop *L)
{
    L->vis.minimized = bs_window_os_minimized(L->winos);
    L->vis.display_off = bs_window_os_display_off(L->winos);
    bool hidden = bs_visibility_hidden(&L->vis);
    if (hidden != L->hidden && !hidden)
        L->dirty = true;
    L->hidden = hidden;
    return hidden;
}

/* The playback screen shows the Player's picture. */
static bool showing_video(const loop *L, const bs_screen_model *model)
{
    return L->opt->player && model->playback.video;
}

/* Closing mid-film: end the session (the Resume Point is saved) while
 * the Player can still take the command, whichever way the loop ends
 * (quit, the screenshot dev aid, the session's end, the bench), and let
 * the screensaver and sleep back in. Not as a
 * stop Action: an overlay on top, the track picker, would take it, and the
 * session would end only in bs_core_close, after the art workers and the
 * Player are gone (ticket 55). Again is harmless. */
static void stop_for_closing(loop *L)
{
    core_enter(L);
    bs_core_closing(L->core);
    if (L->core)
        follow_playback(L, bs_core_model(L->core));
    hold_awake(L, bs_keep_awake_want(false, false, false)); /* the bench's too */
    core_leave(L);
}

/* The cold start ends at the first Home frame with cards (as --bench
 * counts it): its stages go to the log once. */
static void cold_start_frame(loop *L, const bs_screen_model *model)
{
    bs_cold_mark(BS_COLD_FIRST_FRAME);
    if (L->cold_logged)
        return;
    const bs_model_screen *top = model->screen_count ? &model->screens[model->screen_count - 1] : NULL;
    bool cards = false;
    if (top && top->kind == BS_SCREEN_home)
        for (size_t i = 0; i < model->section_count; i++)
            cards = cards || model->sections[i].item_count > 0;
    if (!cards)
        return;
    bs_cold_mark(BS_COLD_HOME);
    char stages[512];
    bs_cold_format(stages, sizeof stages);
    BS_LOG_I("ui", "cold start, ms since the process started: %s", stages);
    L->cold_logged = true;
}

/* SDL's gamepad subsystem (HIDAPI, and on Windows XInput, RawInput and
 * Windows.Gaming.Input) can take tens of ms to start: it waits until the
 * first frame is up and the loop has nothing to draw, or a second after the
 * first frame at the latest (O14). */
static void start_pads(loop *L)
{
    L->pads_later = false;
    double t0 = bs_mono_ms();
    bool pads = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (!pads) {
        BS_LOG_W("ui", "no gamepad support (%s): keyboard, remote and mouse only", SDL_GetError());
        return;
    }
    bs_cold_mark(BS_COLD_GAMEPAD);
    BS_LOG_I("ui", "gamepad support started in %.0f ms, %.0f ms after the first frame", bs_mono_ms() - t0,
             t0 - L->first_frame_ms);
    bs_devices_enable_pads(L->devices);
}

/* After a swap: frames back to back faster than the display refreshes
 * mean the swap doesn't wait for vsync (pace_rules.h); logged, as nothing
 * else would show it. */
static void check_vsync_lie(loop *L, double now)
{
    /* Our own pacing sleep (below) is taken out, so the lie ends only when
     * the swap really waits again. */
    double interval = L->last_swap_ms > 0 && !L->slept ? now - L->last_swap_ms - L->paced_ms : -1;
    L->last_swap_ms = now;
    L->slept = false;
    L->paced_ms = 0;
    double period = -1;
    if (interval >= 0) {
        const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(L->window));
        period = dm && dm->refresh_rate > 1 ? 1000.0 / dm->refresh_rate : -1;
    }
    if (bs_pace_lie_feed(&L->lie, interval, period))
        BS_LOG_W("ui", "frames are going out faster than the display's %.0f Hz (%d in a row at under %.1f ms): the "
                       "swap isn't waiting for vsync (a driver setting forcing it off, or the display asleep)",
                 1000.0 / period, 2 * BS_PACE_LIE_FRAMES, period / BS_PACE_LIE_RATIO);
    /* Windows and X11 have nothing else bounding the loop (Wayland's pacer
     * has the stall rule): sleep to the refresh period (UL-13). */
    double nap = bs_pace_lie_sleep_ms(&L->lie, interval, period);
    if (nap > 0 && !bs_pacer_owns_frames(L->pacer)) {
        SDL_Delay((Uint32)(nap + 0.5));
        L->paced_ms = bs_mono_ms() - now;
    }
}

/* Decision 9 (UL-3): tell the core when the output stops showing anything
 * (stalled, or the window hidden, minimised or on a display that is off)
 * and when it shows again, once per change. The core's own Display loss is
 * not reported (bs_loop_presenting). A new core, after Try again, starts
 * out presenting. */
static void tell_presenting(loop *L, const bs_loop_inputs *in)
{
    bs_loop_tell tell = bs_loop_presenting_tell(&L->presenting, bs_core_id(L->core), bs_loop_presenting(in));
    if (tell == BS_LOOP_TELL_NOTHING)
        return;
    core_enter(L);
    if (tell == BS_LOOP_TELL_PRESENTING)
        bs_core_on_presenting(L->core);
    else
        bs_core_on_not_presenting(L->core, L->stalled ? "no frame callback" : bs_visibility_why(&L->vis));
    core_leave(L);
}

static void run(loop *L)
{
    running = L;
    bs_display_adapter_set_timing(L->opt->display, switch_enter, switch_leave, L);
    while (!L->quit) {
        if (L->opt->poll_core) {
            double tc = bs_mono_ms();
            core_enter(L);
            bs_core *core = L->opt->poll_core(L->opt->core_ctx, L->core);
            core_leave(L);
            sec_end(L, BS_SEC_POLL_CORE, tc);
            if (core != L->core) {
                L->core = core;
                L->dirty = true;
                if (!core)
                    break;
            }
        }
        /* With no core nothing drains, and the wake would repeat for ever. */
        if (L->core)
            bs_workers_turn();
        double now = bs_mono_ms();
        if (L->bench) {
            core_enter(L); /* the bench's own Actions */
            bool more = bs_bench_poll(L->bench, L->core, now);
            core_leave(L);
            if (!more)
                break;
        }
        if (L->dev_show_ms > 0 && now >= L->dev_show_ms) {
            /* "hide:<ms>" is over: the window comes back, the script with it. */
            L->dev_show_ms = 0;
            BS_LOG_I("ui", "BIGSCREEN_ACTIONS: the window shows again");
            SDL_ShowWindow(L->window);
            /* The callback asked before the hide never comes (pacer.h). */
            bs_pacer_forget(L->pacer);
            L->stalled = false;
        }
        if (L->dev == DEV_FINISHING && bs_dev_end_due(L->shot_ms, now, false))
            break; /* not drawing (hidden, stalled): the shot is written all the same */
        int64_t dl = bs_core_next_deadline_ms(L->core);
        double tt = outer_begin(L);
        core_enter(L);
        if (dl >= 0 && now >= (double)dl)
            bs_core_tick(L->core);
        after_input(L);
        core_leave(L);
        if (L->quit) {
            outer_end(L, BS_SEC_TICK, tt);
            break; /* a Try again that gave no core leaves L->core NULL (ui.h) */
        }
        check_fullscreen(L, now);
        outer_end(L, BS_SEC_TICK, tt);
        const bs_screen_model *model = bs_core_model(L->core);
        if (model->display_gone != L->display_gone) {
            /* The Display is lost: the window counts as hidden until it is
             * back (ticket 17), or the OS puts it on a live display
             * (display_follow.h). */
            L->display_gone = model->display_gone;
            BS_LOG_I("ui", "%s", !L->display_gone ? "the Display is back: drawing"
                                 : bs_display_follow_hidden(&L->follow, true)
                                     ? "the Display is gone: not drawing"
                                     : "the Display is gone, but the window is on another display: drawing");
            L->dirty = true;
        }
        follow_playback(L, model);
        sync_text_input(L, model);
        double tu = bs_mono_ms();
        if (bs_renderer_update(L->renderer, model, now))
            L->dirty = true;
        sec_end(L, BS_SEC_UPDATE, tu);
        /* Video: a frame every vsync while playing (mpv's display-resample
         * wants every one, ADR 0005); paused or starting, only when mpv has
         * a new frame. */
        bool video = showing_video(L, model);
        bool every_vsync = video && model->playback.phase == BS_PLAYBACK_PLAYING;
        if (video && bs_mpv_player_frame_ready(L->opt->player))
            L->dirty = true;
        double shot = dev_shot_due_ms(L);
        if (shot >= 0 && now >= shot)
            L->dirty = true; /* draw the frame to shoot even if nothing moves */
        if (L->stalled && bs_pacer_wait(L->pacer, now)) {
            BS_LOG_I("ui", "frame callback answered: the output is presenting again");
            L->stalled = false;
            L->dirty = true;
        }

        /* What this pass does (loop_rules.h). hidden first: a window seen
         * again asks for a frame. */
        bool hidden = window_hidden(L);
        bs_loop_inputs in = {
            .now_ms = now,
            .dirty = L->dirty,
            .animations_end_ms = bs_renderer_animations_end(L->renderer, now),
            .every_vsync = every_vsync,
            .hidden = hidden,
            .display_hidden = bs_display_follow_hidden(&L->follow, L->display_gone),
            .stalled = L->stalled,
            .prewarm = L->prewarm && L->first_frame_ms > 0,
            .uploads_pending = bs_renderer_uploads_pending(L->renderer),
            .core_ms = -1, .dev_ms = -1, .bench_ms = -1, .devices_ms = -1, .window_check_ms = -1,
        };
        tell_presenting(L, &in);
        bool drawing = bs_loop_draws(&in);
        /* Pads: updated every frame while drawing, else on the watcher's
         * wake or the HIDAPI poll; and the pointer's hiding. */
        if (L->pads_later && L->first_frame_ms > 0 && (!drawing || now >= L->first_frame_ms + 1000))
            start_pads(L);
        /* libmpv opened on its own thread, so the first Play doesn't open
         * it on this one (ticket 226). */
        if (L->mpv_preload &&
            bs_loop_mpv_preload_due(L->first_frame_ms, L->cold_logged, drawing, in.uploads_pending, now)) {
            L->mpv_preload = false;
            bs_mpv_player_preload(L->opt->player);
        }
        if (L->devices)
            bs_devices_pass(L->devices, drawing, model->playback.phase != BS_PLAYBACK_OFF, now);
        in.core_ms = (double)bs_core_next_deadline_ms(L->core); /* -1 stays -1 */
        in.dev_ms = dev_shot_due_ms(L);
        in.bench_ms = L->bench ? bs_bench_next_deadline_ms(L->bench) : -1;
        in.devices_ms = L->devices ? bs_devices_next_ms(L->devices, playback_on(L)) : -1;
        in.window_check_ms = bs_window_mode_next_check(&L->mode);
        bs_loop_decision d = bs_loop_decide(&in);

        if (d.step == BS_LOOP_PREWARM) {
            /* Idle after the first frame: a little of the renderer's work
             * ahead of need (base-pass programs, common glyphs), then look
             * at events and come back. */
            double tw = bs_mono_ms();
            L->prewarm = bs_renderer_prewarm(L->renderer);
            sec_end(L, BS_SEC_PREWARM, tw);
            poll_events(L);
            continue;
        }
        if (d.step == BS_LOOP_PUMP) {
            /* Art uploading between frames: a frame only once art on
             * screen is ready (renderer.h). */
            double tp = bs_mono_ms();
            bool shown = bs_renderer_pump_uploads(L->renderer, now);
            sec_end(L, BS_SEC_PUMP, tp);
            now = bs_mono_ms();
            d = bs_loop_after_pump(d, now, shown, bs_renderer_uploads_pending(L->renderer));
            if (d.step == BS_LOOP_DRAW) {
                L->dirty = true;
                continue;
            }
        }
        if (d.step == BS_LOOP_SLEEP) {
            sleep_until(L, now, d.wake_ms);
            poll_events(L);
            continue;
        }

        /* BS_LOOP_DRAW */
        poll_events(L);
        if (L->quit)
            break;
        double wait_t0 = bs_mono_ms();
        if (bs_pacer_pending(L->pacer)) {
            if (!bs_pacer_wait(L->pacer, bs_pacer_requested_ms(L->pacer) + BS_PACE_STALL_MS)) {
                BS_LOG_I("ui", "no frame callback for %.0f ms: the output isn't presenting, so drawing stops",
                         BS_PACE_STALL_MS);
                L->stalled = true;
                L->slept = true;
                continue;
            }
        }
        if (L->bench)
            bs_bench_waited(L->bench, wait_t0, bs_mono_ms());
        /* Between the frame callback and the frame: the window before the
         * compositor's latch, so only input is read again (a press during
         * the wait goes into this frame, UL-11); a due tick waits for the
         * next pass, after the swap (ticket 168; loop_rules.h). Nothing
         * waits here on Windows or X11. */
        int64_t due = bs_core_next_deadline_ms(L->core);
        bs_loop_post_wait pw = bs_loop_after_wait(bs_mono_ms() - wait_t0, due >= 0 && bs_mono_ms() >= (double)due);
        bool changed = false;
        if (pw.poll) {
            bs_core *core_before = L->core;
            uint64_t rev_before = bs_core_model(L->core)->revision;
            poll_events(L);
            if (L->quit)
                break;
            changed = bs_loop_update_after_wait(true, L->core == core_before, rev_before,
                                                bs_core_model(L->core)->revision);
            if (changed || pw.tick) {
                tt = outer_begin(L);
                core_enter(L);
                if (pw.tick)
                    bs_core_tick(L->core);
                after_input(L);
                core_leave(L);
                outer_end(L, BS_SEC_TICK, tt);
                if (L->quit)
                    break;
            }
            if (window_hidden(L) || bs_display_follow_hidden(&L->follow, L->display_gone))
                continue; /* dirty stays: drawn once it can be seen */
        }
        /* Events (the poll before the wait, or a press after it) may have
         * changed the model; draw the latest. The renderer's update does
         * nothing when the revision it last saw hasn't moved, so the frame
         * then draws the model as the pass read it. */
        now = bs_mono_ms();
        model = bs_core_model(L->core);
        tu = bs_mono_ms();
        bs_renderer_update(L->renderer, model, now);
        sec_end(L, BS_SEC_UPDATE, tu);
        video = showing_video(L, model);
        /* The video first, into the default framebuffer, without waiting
         * for its target time; the UI goes on top (renderer.h). */
        if (L->bench)
            bs_bench_frame_begin(L->bench);
        double td = bs_mono_ms();
        /* HDR10 (.scratch/hdr-output): the video and the UI drawn apart,
         * then put together in PQ (hdr_compose.h). */
        bool hdr = video && bs_mpv_player_hdr_frame(L->opt->player);
        unsigned video_fbo = 0, ui_fbo = 0;
        if (hdr) {
            video_fbo = bs_hdr_compose_video_target(L->fb_w, L->fb_h);
            ui_fbo = video_fbo ? bs_hdr_compose_ui_target(L->fb_w, L->fb_h) : 0;
            if (!ui_fbo)
                video_fbo = 0;
            hdr = ui_fbo != 0;
            if (!hdr) /* only this frame is drawn as SDR from PQ pixels */
                bs_mpv_player_hdr_compose_failed(L->opt->player);
        }
        if (video)
            bs_mpv_player_render(L->opt->player, video_fbo, L->fb_w, L->fb_h);
        bs_gfx_set_target(ui_fbo);
        bs_renderer_draw(L->renderer, model, L->fb_w, L->fb_h, now);
        bs_gfx_set_target(0);
        if (ui_fbo)
            bs_hdr_compose_finish(L->fb_w, L->fb_h);
        if (L->opt->player)
            bs_mpv_player_hdr_shown(L->opt->player, hdr); /* this frame's tag, before its swap */
        if (hdr != L->hdr_frames) {
            if (!hdr)
                bs_hdr_compose_release();
            BS_LOG_I("hdr", "frames %s", hdr ? "go out as HDR10 (PQ, BT.2020)" : "back to SDR");
            L->hdr_frames = hdr;
        }
        sec_end(L, BS_SEC_DRAW, td);
        if (L->bench)
            bs_bench_frame_end(L->bench);
        /* A frame drawn mid-animation is followed by one more, so the last
         * frame shows the exact end state even if it falls between vsyncs. */
        bool mid_animation = bs_renderer_animations_end(L->renderer, now) >= 0;
        L->dirty = mid_animation;
        L->frames++;
        bool last = false; /* the dev aids' last frame: on screen, then the loop ends */
        if (L->dev != DEV_OFF) {
            int64_t next = bs_core_next_deadline_ms(L->core);
            bool settled = !mid_animation && (next < 0 || next > now);
            core_enter(L); /* the dev actions */
            last = dev_after_draw(L, now, settled);
            core_leave(L);
            /* Waiting for a settled frame has no deadline of its own: one
             * that wasn't settled (a core deadline was due) is followed by
             * another, since a wake no longer draws one. */
            if (!settled && (L->dev == DEV_WAIT_SETTLE ||
                             (L->dev == DEV_WAIT_SHOT && L->opt->screenshot_delay_ms < 0)))
                L->dirty = true;
        }
        double swap_t0 = bs_mono_ms();
        bs_pacer_before_swap(L->pacer, swap_t0);
        SDL_GL_SwapWindow(L->window);
        bs_pacer_after_swap(L->pacer); /* Windows: DwmFlush (pacer_win32.c) */
        /* Nothing else runs meanwhile, window messages included: past 5 s
         * Windows shows its "Not Responding" ghost (ticket 34). */
        sec_end(L, BS_SEC_SWAP, swap_t0);
        if (last)
            break;
        check_vsync_lie(L, bs_mono_ms());
        if (!L->first_frame_ms) {
            L->first_frame_ms = bs_mono_ms();
            if (!L->targeted) {
                double t0 = bs_mono_ms(), took;
                target_display(L);
                sec_end(L, BS_SEC_AFTER_SWAP, t0);
                took = bs_mono_ms() - t0;
                if (took >= 0.5) /* Windows reads the Displays; Linux has nothing to do */
                    BS_LOG_I("ui", "the Display the window is on, found after the first frame in %.1f ms", took);
            }
        }
        if (!L->cold_logged)
            cold_start_frame(L, model);
        if (L->bench)
            bs_bench_swapped(L->bench, bs_mono_ms(), model);
        if (video)
            bs_mpv_player_report_swap(L->opt->player);
        if (!L->first_shown) {
            /* After the first frame's marks, so neither it nor the cold
             * start waits for this (ticket 57). */
            L->first_shown = true;
            double ta = bs_mono_ms();
            bs_renderer_first_frame_shown(L->renderer);
            sec_end(L, BS_SEC_AFTER_SWAP, ta);
        }
    }
    stop_for_closing(L);
    bs_display_adapter_set_timing(L->opt->display, NULL, NULL, NULL);
    running = NULL;
    free(L->dev_actions);
    L->dev_actions = NULL;
}

bool bs_ui_end_session(void)
{
    loop *L = running;
    if (!L)
        return false;
    L->quit = true;
    if (!bs_core_calls_end_session(&L->calls)) {
        /* Taken inside a call into the core (a mode switch): closing the
         * session now would re-enter it. The caller puts the Display
         * back now; core_leave closes the session (UL-15). */
        BS_LOG_I("ui", "the session is ending inside a call into the core: stopping once it returns");
        bs_ui_wake(BS_WAKE_QUIT);
        return true;
    }
    BS_LOG_I("ui", "the session is ending: stopping as the window closes");
    stop_for_closing(L);
    bs_ui_wake(BS_WAKE_QUIT); /* the loop may be asleep in SDL_WaitEvent, which this message didn't end */
    return true;
}

/* The core, once: given, or waited for (ui.h's await_core). */
static bs_core *await_core(bs_core *core, const bs_ui_options *opt, bool *awaited)
{
    if (core || *awaited || !opt->await_core)
        return core;
    *awaited = true;
    return opt->await_core(opt->core_ctx);
}

int bs_ui_run(bs_core *core, const bs_ui_options *opt, char **error)
{
    bool awaited = false;
    setlocale(LC_TIME, ""); /* "Ends at" follows the Household's 12/24-hour clock */
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1"); /* let the TV sleep */
    /* The inhibit's reason, while playing (or for the whole bench). */
    SDL_SetHint(SDL_HINT_SCREENSAVER_INHIBIT_ACTIVITY_NAME, opt->bench ? "Running a benchmark" : "Playing a video");
    SDL_SetHint(SDL_HINT_APP_ID, "io.github.ctcherry.bigscreen");
    /* ADR 0004: SDL never polls the pads behind the loop's back; the pad
     * watcher wakes it and it calls SDL_UpdateJoysticks (devices.c). */
    SDL_SetHint(SDL_HINT_AUTO_UPDATE_JOYSTICKS, "0");
    /* Windows: SDL would hold the system timer at 1 ms (timeBeginPeriod)
     * for as long as it runs, which costs power while idle (research #6).
     * Frames are paced by the swap and DwmFlush, not by timers.
     * BIGSCREEN_EXP_TIMER_RES=1 asks for it as before. */
    const char *res = bs_switch_text("BIGSCREEN_EXP_TIMER_RES");
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, res ? res : "0");
    bs_cold_set_origin(bs_mono_ms() - bs_bench_os_since_start_ms());
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        await_core(core, opt, &awaited); /* nothing left running */
        *error = bs_xasprintf("bigscreen couldn't open its window (%s). Start it from a desktop session.",
                              SDL_GetError());
        return 1;
    }
    bs_cold_mark(BS_COLD_SDL);
    loop L = {.core = core, .opt = opt, .dirty = true, .prewarm = true};
    /* BIGSCREEN_EXP_LATE_PADS=0: the gamepad subsystem before the window,
     * as before O14. */
    L.pads_later = bs_switch_on("BIGSCREEN_EXP_LATE_PADS");
    bool pads = false;
    if (!L.pads_later) {
        pads = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
        if (!pads)
            BS_LOG_W("ui", "no gamepad support (%s): keyboard, remote and mouse only", SDL_GetError());
        else
            bs_cold_mark(BS_COLD_GAMEPAD);
    }
    L.dev = bs_dev_aids_wanted(opt->screenshot_path, opt->actions) ? DEV_WAIT_SETTLE : DEV_OFF;
    int rc = 1;
    SDL_GLContext ctx = NULL;

    Uint32 type = SDL_RegisterEvents(1);
    atomic_store(&wake_type, type == 0 || type == (Uint32)-1 ? 0u : type);

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    /* No alpha channel: the compositor then knows the window is opaque, so
     * it neither blends it nor draws what is behind it (ticket 27). */
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
    /* HDR output (.scratch/hdr-output): PQ needs 10 bits a channel, so on
     * Wayland the window asks for them (still no alpha); a driver without
     * such a config gets the 8-bit one, and HDR films stay SDR. */
    bool ten_bit = opt->hdr_output && SDL_strcmp(SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "", "wayland") == 0;
    if (ten_bit) {
        SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 10);
        SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 10);
        SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 10);
    }

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    int w = 1920, h = 1080;
    bool fixed = opt->window_w > 0 && opt->window_h > 0;
    if (fixed) {
        /* Dev (BIGSCREEN_WINDOW_SIZE): not resizable, so the window manager
         * leaves its size alone. Sized in framebuffer pixels below, once
         * the window's pixel density is known. */
        w = opt->window_w;
        h = opt->window_h;
    } else if (opt->windowed) {
        /* A normal window, as F's first one: two thirds of the display's
         * usable area (centred below). */
        SDL_Rect usable;
        if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable)) {
            bs_window_mode none;
            bs_window_mode_init(&none, false);
            bs_window_rect r = bs_window_mode_windowed_rect(&none, (bs_window_rect){usable.x, usable.y, usable.w, usable.h});
            w = r.w;
            h = r.h;
        }
        flags |= SDL_WINDOW_RESIZABLE;
    } else {
        /* Borderless desktop fullscreen (no exclusive mode: the Display's
         * rate is the switcher's). Resizable for when F makes it a window. */
        SDL_Rect bounds;
        if (SDL_GetDisplayBounds(SDL_GetPrimaryDisplay(), &bounds)) {
            w = bounds.w;
            h = bounds.h;
        }
        flags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_RESIZABLE;
    }
    L.fixed = fixed;
    bs_window_mode_init(&L.mode, (flags & SDL_WINDOW_FULLSCREEN) != 0);
    bs_window_mode_set_relock(&L.mode, opt->relock_ms);
    L.window = SDL_CreateWindow("bigscreen", w, h, flags);
    if (!L.window && ten_bit) {
        BS_LOG_W("ui", "no 10-bit window (%s): 8-bit, so HDR films stay SDR", SDL_GetError());
        ten_bit = false;
        SDL_GL_ResetAttributes();
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
        SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 0);
        L.window = SDL_CreateWindow("bigscreen", w, h, flags);
    }
    if (!L.window) {
        *error = bs_xasprintf("bigscreen couldn't open its window (%s).", SDL_GetError());
        goto out;
    }
    bs_cold_mark(BS_COLD_WINDOW);
    if (opt->windowed && !fixed)
        SDL_SetWindowPosition(L.window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    ctx = SDL_GL_CreateContext(L.window);
    if (!ctx) {
        *error = bs_xasprintf("bigscreen needs OpenGL 3.3, and the driver refused it (%s).", SDL_GetError());
        goto out;
    }
    bs_cold_mark(BS_COLD_CONTEXT);
    /* The steps from the context to the shaders mark, for the log (ticket
     * 32: ~130 ms on winbox with every program from a saved binary). */
    double t_at[4], t_bench = 0;
    t_at[0] = bs_mono_ms();
    L.pacer = bs_pacer_create(L.window);
    t_at[1] = bs_mono_ms();
    SDL_SyncWindow(L.window);
    if (fixed) {
        /* A HiDPI output (scale 2) doubles the window's pixels: shrink its
         * logical size so the framebuffer is the size asked for. */
        float density = SDL_GetWindowPixelDensity(L.window);
        if (density > 0 && (density < 0.99f || density > 1.01f)) {
            SDL_SetWindowSize(L.window, (int)lroundf((float)opt->window_w / density),
                              (int)lroundf((float)opt->window_h / density));
            SDL_SyncWindow(L.window);
        }
    }
    SDL_GetWindowSizeInPixels(L.window, &L.fb_w, &L.fb_h);
    if (!L.mode.fullscreen) { /* where F's window goes back to */
        bs_window_rect r;
        SDL_GetWindowPosition(L.window, &r.x, &r.y);
        SDL_GetWindowSize(L.window, &r.w, &r.h);
        bs_window_mode_placed(&L.mode, r);
    }
    t_at[2] = bs_mono_ms();
    /* Which Display it is on: after the first frame (target_display). */
    BS_LOG_I("ui", "SDL %d.%d.%d, %s, GL %s (%s), %dx%d pixels", SDL_MAJOR_VERSION, SDL_MINOR_VERSION,
             SDL_MICRO_VERSION, SDL_GetCurrentVideoDriver(), (const char *)glGetString(GL_VERSION),
             (const char *)glGetString(GL_RENDERER), L.fb_w, L.fb_h);
    t_at[3] = bs_mono_ms();
    /* Before the renderer (its upload context) and the workers: the bench
     * samples one plain GL window and context as the driver baseline. */
    if (opt->bench) {
        double t_b = bs_mono_ms();
        L.bench = bs_bench_create(L.window, bs_pacer_owns_frames(L.pacer), bs_pacer_label(L.pacer, false),
                                  bs_pacer_label(L.pacer, true));
        bs_pacer_set_observer(L.pacer, bs_bench_frame_callback, L.bench);
        bs_bench_set_presentation(L.bench, bs_pacer_set_presentation(L.pacer, bs_bench_presented, L.bench));
        /* The baseline sample is a pause in the cold start (bs_cold_pause):
         * this step is the rest of the bench's setup, not the program cache. */
        t_bench = bs_cold_span_ms(t_b, bs_mono_ms());
        hold_awake(&L, bs_keep_awake_want(false, true, false)); /* from here, not the first pass */
    }
    double t_cache = bs_mono_ms();
    bs_gfx_set_program_cache(opt->cache_dir);
    double t_done = bs_mono_ms();
    L.renderer = bs_renderer_create(opt->font_dir, opt->art_dir, opt->art_store, error);
    double stage = bs_cold_ms(BS_COLD_SHADERS) >= 0 ? bs_cold_ms(BS_COLD_SHADERS) - bs_cold_ms(BS_COLD_CONTEXT) : -1;
    BS_LOG_I("ui", "context to shaders, ms: pacer %.1f, window sync %.1f, GL strings %.1f, program cache %.1f, bench setup less its baseline %.1f, "
                   "then the batch drawer (above); %.0f in all",
             bs_cold_span_ms(t_at[0], t_at[1]), bs_cold_span_ms(t_at[1], t_at[2]), bs_cold_span_ms(t_at[2], t_at[3]),
             bs_cold_span_ms(t_cache, t_done), t_bench, stage);
    if (!L.renderer)
        goto out;
    bs_cold_mark(BS_COLD_RENDERER);
    bs_renderer_set_artwork(L.renderer, opt->artwork);
    if (L.bench)
        bs_bench_set_textures(L.bench, bs_renderer_textures(L.renderer));
    if (L.bench) /* ticket 256: idle waits for the Artwork Pipeline to go quiet */
        bs_bench_set_artwork(L.bench, opt->artwork);
    if (opt->player) {
        /* HDR10 needs a 10-bit framebuffer (.scratch/hdr-output). */
        GLint fb_bits = 0;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_BACK_LEFT, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE,
                                              &fb_bits);
        if (ten_bit)
            BS_LOG_I("ui", "the window's framebuffer: %d bits a channel (10 asked, for HDR output)", (int)fb_bits);
        bs_mpv_player_set_fb_bits(opt->player, (int)fb_bits);
        bs_mpv_player_attach(opt->player, L.window);
    }
    /* Not under --bench: its Player is a stand-in, and the library's
     * open would only take a core and the disk from the phases it times.
     * BIGSCREEN_EXP_MPV_PRELOAD=0: opened by the first Play, as before. */
    L.mpv_preload = opt->player && !L.bench && bs_switch_on("BIGSCREEN_EXP_MPV_PRELOAD");
    double adapter_join = bs_mono_ms(); /* bs_workers_start joins the Display adapter's opener */
    bs_workers_start(opt);
    if (L.bench) /* ticket 86: the cold start counts what the baseline sample hid of it */
        bs_bench_set_adapter(L.bench, adapter_join, bs_display_adapter_opened_at_ms(opt->display));
    L.devices = bs_devices_start(L.window, pads);
    bs_ui_raise_attach(L.window); /* a second launch can now raise it */
    bs_window_os_set_icons(L.window);
    L.winos = bs_window_os_attach(L.window);
    {
        char styles[256];
        BS_LOG_I("ui", "the window starts %s%s", L.mode.fullscreen ? "fullscreen" : "as a window",
                 window_styles(&L, styles, sizeof styles));
    }
    bs_cold_mark(BS_COLD_WORKERS);
    L.core = await_core(L.core, opt, &awaited);
    if (!L.core) {
        *error = bs_xstrdup("bigscreen couldn't open its library.");
        goto out;
    }

    run(&L);
    BS_LOG_I("ui", "window closed after %ld frames", L.frames);
    BS_LOG_I("ui", "wakes: http %lu, fs %lu, art %lu (%lu asked for a frame), player %lu, display %lu, raise %lu, "
                   "pads %lu, loader %lu, startup %lu, window %lu, quit %lu",
             L.wakes[0], L.wakes[1], L.wakes[2], L.art_frames, L.wakes[3], L.wakes[4], L.wakes[5], L.wakes[6],
             L.wakes[7], L.wakes[8], L.wakes[9], L.wakes[10]);
    rc = 0;
    if (L.bench)
        bs_pacer_drain(L.pacer, 100); /* the last frames' presentation feedback */
    if (L.bench && !bs_bench_finish(L.bench, SDL_GetCurrentVideoDriver(), (const char *)glGetString(GL_RENDERER),
                                    L.fb_w, L.fb_h))
        rc = 1; /* a bar failed (the report says which) */

out:
    await_core(L.core, opt, &awaited); /* a failure before the first frame: nothing left running */
    hold_awake(&L, bs_keep_awake_want(false, false, false)); /* the bench's, when the loop never ran */
    bs_window_os_detach(L.winos);
    bs_ui_raise_detach();
    /* Off the screen before the slow part: the Player's stop wait (up to
     * 2 s, mpv_stop.h) and teardown below would otherwise leave the last
     * film frame frozen there (UL-5). Hidden, not destroyed: the GL
     * context stays current for mpv_render_context_free. */
    if (L.window)
        SDL_HideWindow(L.window);
    bs_devices_stop(L.devices);
    bs_workers_stop(opt);
    if (opt->player)
        bs_mpv_player_detach(opt->player); /* while the GL context is current */
    atomic_store(&wake_type, 0u);
    bs_bench_destroy(L.bench);
    bs_renderer_destroy(L.renderer);
    bs_pacer_destroy(L.pacer);
    if (ctx)
        SDL_GL_DestroyContext(ctx);
    if (L.window)
        SDL_DestroyWindow(L.window);
    SDL_Quit();
    return rc;
}
