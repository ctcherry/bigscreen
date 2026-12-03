/*
 * The Platform Loop (spec module 15) and the window: everything that needs
 * SDL, GL or Wayland. The CLI calls bs_ui_run only for a plain launch with
 * a valid config, so `--check` and `paths` never initialise SDL.
 *
 * The loop (ADR 0004):
 *   - blocks in SDL_WaitEvent / SDL_WaitEventTimeout until an event, the
 *     core's next deadline (bs_core_next_deadline_ms) or, while the output
 *     is stalled, the 250 ms poll;
 *   - draws only while the Screen Model changed (its revision moved) or a
 *     renderer animation runs, and never while hidden, minimised or occluded;
 *   - paces frames with bs_pacer (Wayland frame callback, else swap
 *     interval 1);
 *   - while the playback screen shows video, renders the Player's frame
 *     (player_mpv.h) every vsync under the UI, and reports each swap.
 *
 * Waking the loop from another thread: call bs_ui_wake(BS_WAKE_...) with
 * what arrived. It pushes one SDL user event (registered at start-up;
 * coalesced, so a burst of calls costs one wakeup; the bits of the burst
 * are ORed). A worker never calls the core: it puts its result on its own
 * locked queue and wakes the loop, and the loop drains the queues the wake
 * names into the core on its thread (the "on wake" step in loop.c, which
 * calls workers.c: HTTP answers into the core, finished art into the
 * renderer), then re-reads the Screen Model. A wake draws a frame only
 * when what it brought changes the screen (the revision moved, or art the
 * last frame asked for).
 */
#ifndef BS_UI_H
#define BS_UI_H

#include <stdbool.h>

#include "core/core.h"

typedef struct bs_ui_options {
    const char *font_dir; /* holds Inter-*.ttf */
    const char *cache_dir; /* linked GL programs are saved under it (gfx.h); NULL = not saved */
    bool windowed;        /* start in a normal window, two thirds of the display
                             ([ui] fullscreen = false, or BIGSCREEN_WINDOWED);
                             F toggles (ticket 34) */
    /* Dev (BIGSCREEN_WINDOW_SIZE): a window of exactly this many
     * framebuffer pixels, not resizable, so the window manager neither
     * maximises nor tiles it (a true 16:9 frame for screenshots). Implies
     * windowed. 0 = the default window. */
    int window_w, window_h;
    /* The longest re-lock hold the config sets (bs_display_longest_relock_ms):
     * the fullscreen check after a switch waits past it. 0 unknown. */
    double relock_ms;
    /* [playback] hdr_output: on Wayland the window asks for a 10-bit
     * framebuffer, for HDR10 frames (.scratch/hdr-output). */
    bool hdr_output;
    bool bench;           /* `--bench` (bench.h): run the scripted tour, report, end; rc 1 if a bar failed */
    /* Dev aids (BIGSCREEN_SCREENSHOT, BIGSCREEN_ACTIONS,
     * BIGSCREEN_SCREENSHOT_DELAY_MS): */
    const char *screenshot_path; /* write a frame as PNG, then exit */
    const char *actions;         /* "down,right,key:Down,wait:500,hold:right,...": Actions
                                    or keys (see send_dev_actions in loop.c), once the
                                    first frame settles; without a screenshot the app
                                    then keeps running */
    double screenshot_delay_ms;  /* < 0: shoot the next settled frame; else the
                                    first frame this long after the actions (with
                                    none, after the first settled frame) */
    /* The Artwork Pipeline (may be NULL): its finished handles are drained
     * on wake, and the renderer's texture cache reads art_dir. */
    struct bs_artwork *artwork;
    const char *art_dir;
    struct bs_art_store *art_store; /* where the art is read (ticket 37b); NULL = the files in art_dir */
    /* The libmpv Player (may be NULL): attached to the window here, its
     * events drained on wake, its frames drawn under the playback screen. */
    struct bs_mpv_player *player;
    /* Try again on the Error page (ticket 20): when the Screen Model says
     * retry_requested the loop calls this to start over (re-read the
     * config and check the dirs at once, the Media Share's folders as at
     * first launch, off the loop thread; open a new core) and carries on
     * with the core it returns, in the same window. The callback closes
     * `old` itself, since the new core may need what it was built from
     * replaced first. NULL return = give up: the loop ends. */
    bs_core *(*restart)(void *ctx, bs_core *old);
    void *restart_ctx;
    /* The Display port's adapter (may be NULL): its watcher wakes the loop,
     * its answers are drained into the core on wake (ticket 10). */
    struct bs_display_adapter *display;
    /* With no core given to bs_ui_run: the core still opening on another
     * thread, which the window starts beside (ticket 27). Called once,
     * before the first frame, or on the way out if the window fails before
     * that, so nothing is left running; returns the core (NULL = none: the
     * loop ends). */
    bs_core *(*await_core)(void *ctx);
    /* Called on every pass of the loop: startup news that came after the
     * first frame (cli.c: the Media Share's checks). Returns the core to
     * carry on with; a new one replaces `current`, which it closed (NULL =
     * none: the loop ends). Either may be NULL. */
    bs_core *(*poll_core)(void *ctx, bs_core *current);
    void *core_ctx;
} bs_ui_options;

/* Runs until the window is closed. 0, or 1 with *error set to a sentence.
 * `core` may be NULL when options->await_core gives it. */
int bs_ui_run(bs_core *core, const bs_ui_options *options, char **error);

/* Thread-safe; does nothing before bs_ui_run has started. `reasons` is
 * one or more BS_WAKE_* bits: what arrived. */
void bs_ui_wake(unsigned reasons);

/* The sources of a wake. Each names what the loop runs for it (loop.c's
 * wake branch: only the drains named; the drains are bs_workers_drain's).
 * A wake never draws by itself. */
enum {
    BS_WAKE_HTTP = 1u << 0,    /* the network thread: answers for the core */
    BS_WAKE_FS = 1u << 1,      /* a file probe answered, for the core */
    BS_WAKE_ART = 1u << 2,     /* the Artwork Pipeline finished handles, for the renderer */
    BS_WAKE_PLAYER = 1u << 3,  /* mpv: events, a new frame, the audio sink's answer */
    BS_WAKE_DISPLAY = 1u << 4, /* the Display adapter: answers, Display gone or back */
    BS_WAKE_RAISE = 1u << 5,   /* a second launch */
    BS_WAKE_PADS = 1u << 6,    /* the pad watcher; on Windows a HID WM_DEVICECHANGE */
    BS_WAKE_LOADER = 1u << 7,  /* the texture loaders and the upload thread: results for the pump */
    BS_WAKE_STARTUP = 1u << 8, /* cli.c: the shares thread answered (poll_core asks) */
    BS_WAKE_WINDOW = 1u << 9,  /* the OS's say on the window changed (window_os_win32.c) */
    BS_WAKE_QUIT = 1u << 10,   /* bs_ui_end_session */
};
#define BS_WAKE_ALL 0x7ffu

/* The session is ending (Windows: WM_ENDSESSION, at log off or shut down)
 * and the process may be ended as soon as this returns: stops playback as
 * closing the window does, saving the Resume Point, and makes the loop
 * quit. Call it on the loop's thread, from inside the window's message
 * handling. When the message came while the loop thread was inside a call
 * into the core (a mode switch takes sent messages), stopping waits until
 * that call returns, so the core is not re-entered (core_calls.h, UL-15).
 * False when no loop is running. */
bool bs_ui_end_session(void);

#endif
