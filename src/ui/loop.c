/* The Platform Loop; see ui.h. */
#include <SDL3/SDL.h>
#include <epoxy/gl.h>
#include <locale.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"
#include "platform/display_port.h"
#include "ui/dev_aids.h"
#include "ui/devices.h"
#include "ui/display_follow.h"
#include "ui/display_target.h"
#include "ui/gfx.h"
#include "ui/bench.h"
#include "ui/bench_os.h"
#include "ui/cold_start.h"
#include "ui/keep_awake_os.h"
#include "ui/keys.h"
#include "ui/mono.h"
#include "ui/pace_rules.h"
#include "ui/pacer.h"
#include "ui/raise.h"
#include "ui/player_mpv.h"
#include "ui/renderer.h"
#include "ui/screenshot.h"
#include "ui/ui.h"
#include "ui/visibility.h"
#include "ui/window_os.h"
#include "ui/workers.h"

static atomic_uint wake_type;    /* 0 until registered */
static atomic_bool wake_pending; /* coalesces bs_ui_wake bursts */

void bs_ui_wake(void)
{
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
    bool fullscreen;   /* asked for: put back if a display change loses it */
    bool text_input; /* SDL text input is on: the model's wants_text */
    long frames;
    dev_phase dev;
    double actions_at_ms;
    char *dev_actions;      /* the BIGSCREEN_ACTIONS still to send (tokenised in place) */
    char *dev_next;         /* where the next token starts in it */
    double dev_resume_ms;   /* DEV_SENDING: when the next token goes */
    bool screensaver_off;   /* inhibited for the playback session */
    bs_devices *devices;    /* pads, mouse, the pointer's hiding (devices.c) */
    int sub_pos;            /* mpv sub-pos as last set; 0 = not yet */
    bs_bench *bench;        /* --bench's hooks (bench.c); NULL otherwise */
    bool pads_later;        /* SDL_INIT_GAMEPAD waits for the first frame (O14) */
    bool targeted;          /* bs_ui_display_target has run (after the first frame, or before the first press) */
    double first_frame_ms;  /* when the first frame was swapped; 0 = not yet */
    bool cold_logged;       /* the cold start's stages are in the log */
    bool prewarm;           /* idle work ahead of need left (bs_renderer_prewarm) */
    double last_swap_ms;    /* the last swap; 0 = none */
    bool slept;             /* the loop slept since it (the next frame isn't back to back) */
    bs_pace_lie lie;        /* the swap not waiting for vsync (pace_rules.h) */
} loop;

/* The loop while run() runs, for bs_ui_end_session (loop thread only). */
static loop *running;

/* Try again: the CLI starts over and hands back a new core. */
static void restart_core(loop *L)
{
    if (!L->opt->restart) {
        BS_LOG_W("ui", "Try again was chosen, but there is nothing to restart with");
        return;
    }
    BS_LOG_I("ui", "Try again: starting over");
    L->core = L->opt->restart(L->opt->restart_ctx, L->core);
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

/* After anything was fed to the core: follow the model. */
static void after_input(loop *L)
{
    const bs_screen_model *m = bs_core_model(L->core);
    sync_text_input(L, m);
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

/* Playback: the screensaver and lock are inhibited for the whole session
 * (SDL_HINT_VIDEO_ALLOW_SCREENSAVER lets the TV sleep the rest of the
 * time); on Windows the system is held awake too (keep_awake_os.h). The
 * pointer follows devices.c's one rule (1 s still in playback). */
static void follow_playback(loop *L, const bs_screen_model *model)
{
    bool session = model->playback.phase != BS_PLAYBACK_OFF;
    if (session != L->screensaver_off) {
        if (session ? SDL_DisableScreenSaver() : SDL_EnableScreenSaver())
            BS_LOG_D("ui", "screensaver %s", session ? "inhibited" : "allowed again");
        else
            BS_LOG_W("ui", "couldn't %s the screensaver: %s", session ? "inhibit" : "re-enable", SDL_GetError());
        bs_ui_keep_awake_os(session); /* after SDL's, which it replaces on Windows */
        L->screensaver_off = session; /* either way, don't retry every frame */
    }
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
 * OS, never move it back). Fullscreen is put back only if it was lost. */
static void on_window_display_changed(loop *L)
{
    SDL_DisplayID id = SDL_GetDisplayForWindow(L->window);
    const char *name = id ? SDL_GetDisplayName(id) : NULL;
    BS_LOG_I("ui", "the window is now on display %u (%s) at %.0f ms", (unsigned)id, name ? name : "none",
             bs_mono_ms());
    bs_display_follow_moved(&L->follow, id != 0);
    target_display(L); /* the Display to switch moves with it */
    if (L->fullscreen && !(SDL_GetWindowFlags(L->window) & SDL_WINDOW_FULLSCREEN)) {
        BS_LOG_I("ui", "the window lost fullscreen on the move: putting it back");
        if (!SDL_SetWindowFullscreen(L->window, true))
            BS_LOG_W("ui", "couldn't make the window fullscreen again: %s", SDL_GetError());
    }
    L->dirty = true;
}

static void handle_event(loop *L, const SDL_Event *e)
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
         * repeat, long-press). OS key repeat is ignored. */
        if (L->devices)
            bs_devices_other_input(L->devices); /* the pointer goes at once */
        if (!L->core || (e->type == SDL_EVENT_KEY_DOWN && e->key.repeat))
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
    default:
        if (e->type >= SDL_EVENT_DISPLAY_FIRST && e->type <= SDL_EVENT_DISPLAY_LAST) {
            on_display_event(L, e);
            break;
        }
        if (e->type == atomic_load(&wake_type)) {
            atomic_store(&wake_pending, false);
            /* The pad watcher: SDL_UpdateJoysticks queues the pads' events. */
            if (L->devices)
                bs_devices_on_wake(L->devices, bs_mono_ms());
            /* On wake: drain the workers' queues into the core and the
             * renderer (workers.c). */
            double t0 = L->bench ? bs_mono_ms() : 0;
            if (L->core && bs_workers_on_wake(L->core, L->renderer, L->opt))
                L->dirty = true;
            bs_ui_raise_take(L->window); /* a second launch */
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

/* BIGSCREEN_ACTIONS tokens: "right" (an Action: press and release),
 * "hold:right" / "release:right" (one edge), "key:Down" (a key tapped
 * through the key table), "keydown:Right" / "keyup:Right", and
 * "wait:<ms>", which sends the rest that much later. Returns once every
 * token is sent (true) or at a wait (false). */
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
 * the screenshot was written and the loop should end; with actions alone,
 * the app keeps running once they are sent. */
static bool dev_after_draw(loop *L, double now, bool settled)
{
    if (L->dev == DEV_WAIT_SETTLE && settled) {
        if (!L->opt->actions || !L->opt->actions[0]) {
            L->dev = DEV_WAIT_SHOT;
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
    bool due = L->opt->screenshot_delay_ms >= 0 && L->actions_at_ms > 0
                   ? now >= L->actions_at_ms + L->opt->screenshot_delay_ms
                   : settled;
    if (!due)
        return false;
    if (bs_screenshot_write(L->opt->screenshot_path, L->fb_w, L->fb_h))
        BS_LOG_I("ui", "screenshot written to %s (%dx%d)", L->opt->screenshot_path, L->fb_w, L->fb_h);
    else
        BS_LOG_E("ui", "couldn't write the screenshot %s", L->opt->screenshot_path);
    return true;
}

/* The screenshot dev aid's delayed shot: when it is due, or -1. */
static double dev_shot_due_ms(const loop *L)
{
    if (L->dev == DEV_SENDING)
        return L->dev_resume_ms;
    if (L->dev != DEV_WAIT_SHOT || L->opt->screenshot_delay_ms < 0 || L->actions_at_ms <= 0)
        return -1;
    return L->actions_at_ms + L->opt->screenshot_delay_ms;
}

/* A playback session is on: the pointer hides after 1 s. */
static bool playback_on(loop *L) { return L->core && bs_core_model(L->core)->playback.phase != BS_PLAYBACK_OFF; }

static void sleep_until_needed(loop *L, double now, double wake)
{
    int64_t dl = bs_core_next_deadline_ms(L->core);
    if (dl >= 0 && (wake < 0 || (double)dl < wake))
        wake = (double)dl;
    double shot = dev_shot_due_ms(L);
    if (shot >= 0 && (wake < 0 || shot < wake))
        wake = shot;
    if (L->bench) {
        double bd = bs_bench_next_deadline_ms(L->bench);
        if (bd >= 0 && (wake < 0 || bd < wake))
            wake = bd;
        bs_bench_slept(L->bench);
    }
    L->slept = true;
    if (L->stalled && (wake < 0 || now + BS_PACE_STALLED_POLL_MS < wake))
        wake = now + BS_PACE_STALLED_POLL_MS;
    double dev = L->devices ? bs_devices_next_ms(L->devices, playback_on(L)) : -1;
    if (dev >= 0 && (wake < 0 || dev < wake))
        wake = dev;
    SDL_Event e;
    bool got;
    if (wake < 0) {
        got = SDL_WaitEvent(&e);
    } else {
        double ms = wake - now;
        got = SDL_WaitEventTimeout(&e, ms <= 0 ? 0 : (Sint32)ceil(ms));
    }
    if (got)
        handle_event(L, &e);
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

/* Closing mid-film: stop it as Back would (the Resume Point is saved),
 * while the Player can still take the command. Again is harmless. */
static void stop_for_closing(loop *L)
{
    if (L->core && bs_core_model(L->core)->playback.phase != BS_PLAYBACK_OFF)
        bs_core_on_action(L->core, &(bs_action_event){.action = BS_ACTION_STOP});
    if (L->core)
        follow_playback(L, bs_core_model(L->core));
    else if (L->screensaver_off) {
        SDL_EnableScreenSaver();
        bs_ui_keep_awake_os(false);
    }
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
    double interval = L->last_swap_ms > 0 && !L->slept ? now - L->last_swap_ms : -1;
    L->last_swap_ms = now;
    L->slept = false;
    double period = -1;
    if (interval >= 0) {
        const SDL_DisplayMode *dm = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(L->window));
        period = dm && dm->refresh_rate > 1 ? 1000.0 / dm->refresh_rate : -1;
    }
    if (bs_pace_lie_feed(&L->lie, interval, period))
        BS_LOG_W("ui", "frames are going out faster than the display's %.0f Hz (%d in a row at under %.1f ms): the "
                       "swap isn't waiting for vsync (a driver setting forcing it off, or the display asleep)",
                 1000.0 / period, 2 * BS_PACE_LIE_FRAMES, period / BS_PACE_LIE_RATIO);
}

static void run(loop *L)
{
    running = L;
    while (!L->quit) {
        if (L->opt->poll_core) {
            bs_core *core = L->opt->poll_core(L->opt->core_ctx, L->core);
            if (core != L->core) {
                L->core = core;
                L->dirty = true;
                if (!core)
                    break;
            }
        }
        double now = bs_mono_ms();
        if (L->bench && !bs_bench_poll(L->bench, L->core, now))
            break;
        int64_t dl = bs_core_next_deadline_ms(L->core);
        if (dl >= 0 && now >= (double)dl)
            bs_core_tick(L->core);
        after_input(L);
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
        if (bs_renderer_update(L->renderer, model, now))
            L->dirty = true;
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

        bool animating = bs_renderer_animations_end(L->renderer, now) > now;
        bool hidden = window_hidden(L);
        bool drawing = (L->dirty || animating || every_vsync) && !hidden &&
                       !bs_display_follow_hidden(&L->follow, L->display_gone) && !L->stalled;
        /* Pads: updated every frame while drawing, else on the watcher's
         * wake or the HIDAPI poll; and the pointer's hiding. */
        if (L->pads_later && L->first_frame_ms > 0 && (!drawing || now >= L->first_frame_ms + 1000))
            start_pads(L);
        if (L->devices)
            bs_devices_pass(L->devices, drawing, model->playback.phase != BS_PLAYBACK_OFF, now);
        if (!drawing && L->prewarm && L->first_frame_ms > 0) {
            /* Idle after the first frame: a little of the renderer's work
             * ahead of need (base-pass programs, common glyphs), then look
             * at events and come back. */
            L->prewarm = bs_renderer_prewarm(L->renderer);
            SDL_Event e;
            while (!L->quit && SDL_PollEvent(&e))
                handle_event(L, &e);
            continue;
        }
        if (!drawing) {
            /* Art uploading between frames: a frame only once art on
             * screen is ready (renderer.h). */
            double pump = -1;
            if (!hidden && !bs_display_follow_hidden(&L->follow, L->display_gone) && !L->stalled &&
                bs_renderer_uploads_pending(L->renderer)) {
                if (bs_renderer_pump_uploads(L->renderer, now)) {
                    L->dirty = true;
                    continue;
                }
                pump = now + BS_UPLOAD_PUMP_MS;
            }
            sleep_until_needed(L, now, pump);
            SDL_Event e;
            while (!L->quit && SDL_PollEvent(&e))
                handle_event(L, &e);
            continue;
        }

        SDL_Event e;
        while (!L->quit && SDL_PollEvent(&e))
            handle_event(L, &e);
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
        /* Events may have changed the model; draw the latest. */
        now = bs_mono_ms();
        model = bs_core_model(L->core);
        bs_renderer_update(L->renderer, model, now);
        video = showing_video(L, model);
        /* The video first, into the default framebuffer, without waiting
         * for its target time; the UI goes on top (renderer.h). */
        if (L->bench)
            bs_bench_frame_begin(L->bench);
        if (video)
            bs_mpv_player_render(L->opt->player, L->fb_w, L->fb_h);
        bs_renderer_draw(L->renderer, model, L->fb_w, L->fb_h, now);
        if (L->bench)
            bs_bench_frame_end(L->bench);
        /* A frame drawn mid-animation is followed by one more, so the last
         * frame shows the exact end state even if it falls between vsyncs. */
        bool mid_animation = bs_renderer_animations_end(L->renderer, now) >= 0;
        L->dirty = mid_animation;
        L->frames++;
        if (L->dev != DEV_OFF) {
            int64_t next = bs_core_next_deadline_ms(L->core);
            bool settled = !mid_animation && (next < 0 || next > now);
            if (dev_after_draw(L, now, settled))
                break;
        }
        bs_pacer_before_swap(L->pacer, bs_mono_ms());
        SDL_GL_SwapWindow(L->window);
        bs_pacer_after_swap(L->pacer); /* Windows: DwmFlush (pacer_win32.c) */
        check_vsync_lie(L, bs_mono_ms());
        if (!L->first_frame_ms) {
            L->first_frame_ms = bs_mono_ms();
            if (!L->targeted) {
                double t0 = bs_mono_ms(), took;
                target_display(L);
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
    }
    stop_for_closing(L);
    running = NULL;
    free(L->dev_actions);
    L->dev_actions = NULL;
}

bool bs_ui_end_session(void)
{
    loop *L = running;
    if (!L)
        return false;
    BS_LOG_I("ui", "the session is ending: stopping as the window closes");
    stop_for_closing(L);
    L->quit = true;
    bs_ui_wake(); /* the loop may be asleep in SDL_WaitEvent, which this message didn't end */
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
    SDL_SetHint(SDL_HINT_SCREENSAVER_INHIBIT_ACTIVITY_NAME, "Playing a video"); /* the inhibit, while playing */
    SDL_SetHint(SDL_HINT_APP_ID, "io.github.ctcherry.bigscreen");
    /* ADR 0004: SDL never polls the pads behind the loop's back; the pad
     * watcher wakes it and it calls SDL_UpdateJoysticks (devices.c). */
    SDL_SetHint(SDL_HINT_AUTO_UPDATE_JOYSTICKS, "0");
    /* Windows: SDL would hold the system timer at 1 ms (timeBeginPeriod)
     * for as long as it runs, which costs power while idle (research #6).
     * Frames are paced by the swap and DwmFlush, not by timers.
     * BIGSCREEN_EXP_TIMER_RES=1 asks for it as before. */
    const char *res = getenv("BIGSCREEN_EXP_TIMER_RES");
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, res && res[0] ? res : "0");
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
    const char *late = getenv("BIGSCREEN_EXP_LATE_PADS");
    L.pads_later = !late || strcmp(late, "0") != 0;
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
        flags |= SDL_WINDOW_RESIZABLE;
    } else {
        SDL_Rect bounds;
        if (SDL_GetDisplayBounds(SDL_GetPrimaryDisplay(), &bounds)) {
            w = bounds.w;
            h = bounds.h;
        }
        flags |= SDL_WINDOW_FULLSCREEN;
        L.fullscreen = true;
    }
    L.window = SDL_CreateWindow("bigscreen", w, h, flags);
    if (!L.window) {
        *error = bs_xasprintf("bigscreen couldn't open its window (%s).", SDL_GetError());
        goto out;
    }
    bs_cold_mark(BS_COLD_WINDOW);
    ctx = SDL_GL_CreateContext(L.window);
    if (!ctx) {
        *error = bs_xasprintf("bigscreen needs OpenGL 3.3, and the driver refused it (%s).", SDL_GetError());
        goto out;
    }
    bs_cold_mark(BS_COLD_CONTEXT);
    /* The steps from the context to the shaders mark, for the log (ticket
     * 32: ~130 ms on winbox with every program from a saved binary). */
    double step[5], t_step = bs_mono_ms();
    L.pacer = bs_pacer_create(L.window);
    step[0] = bs_mono_ms() - t_step, t_step += step[0];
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
    step[1] = bs_mono_ms() - t_step, t_step += step[1];
    /* Which Display it is on: after the first frame (target_display). */
    BS_LOG_I("ui", "SDL %d.%d.%d, %s, GL %s (%s), %dx%d pixels", SDL_MAJOR_VERSION, SDL_MINOR_VERSION,
             SDL_MICRO_VERSION, SDL_GetCurrentVideoDriver(), (const char *)glGetString(GL_VERSION),
             (const char *)glGetString(GL_RENDERER), L.fb_w, L.fb_h);
    step[2] = bs_mono_ms() - t_step, t_step += step[2];
    /* Before the renderer (its upload context) and the workers: the bench
     * samples one plain GL window and context as the driver baseline. */
    if (opt->bench) {
        L.bench = bs_bench_create(L.window, bs_pacer_owns_frames(L.pacer), bs_pacer_label(L.pacer, false),
                                  bs_pacer_label(L.pacer, true));
        bs_pacer_set_observer(L.pacer, bs_bench_frame_callback, L.bench);
    }
    bs_gfx_set_program_cache(opt->cache_dir);
    step[3] = bs_mono_ms() - t_step, t_step += step[3];
    L.renderer = bs_renderer_create(opt->font_dir, opt->art_dir, error);
    step[4] = bs_cold_ms(BS_COLD_SHADERS) >= 0 ? bs_cold_ms(BS_COLD_SHADERS) - bs_cold_ms(BS_COLD_CONTEXT) : -1;
    BS_LOG_I("ui", "context to shaders, ms: pacer %.1f, window sync %.1f, GL strings %.1f, program cache %.1f, "
                   "then the batch drawer (above); %.0f in all",
             step[0], step[1], step[2], step[3], step[4]);
    if (!L.renderer)
        goto out;
    bs_cold_mark(BS_COLD_RENDERER);
    bs_renderer_set_artwork(L.renderer, opt->artwork);
    if (L.bench)
        bs_bench_set_textures(L.bench, bs_renderer_textures(L.renderer));
    if (opt->player)
        bs_mpv_player_attach(opt->player, L.window);
    bs_workers_start(opt);
    L.devices = bs_devices_start(L.window, pads);
    bs_ui_raise_attach(L.window); /* a second launch can now raise it */
    bs_window_os_set_icons(L.window);
    L.winos = bs_window_os_attach(L.window);
    bs_cold_mark(BS_COLD_WORKERS);
    L.core = await_core(L.core, opt, &awaited);
    if (!L.core) {
        *error = bs_xstrdup("bigscreen couldn't open its library.");
        goto out;
    }

    run(&L);
    BS_LOG_I("ui", "window closed after %ld frames", L.frames);
    rc = 0;
    if (L.bench && !bs_bench_finish(L.bench, SDL_GetCurrentVideoDriver(), (const char *)glGetString(GL_RENDERER),
                                    L.fb_w, L.fb_h))
        rc = 1; /* a bar failed (the report says which) */

out:
    await_core(L.core, opt, &awaited); /* a failure before the first frame: nothing left running */
    bs_window_os_detach(L.winos);
    bs_ui_raise_detach();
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
