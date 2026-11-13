/*
 * What a plain launch has around the core, per OS (ADR 0012). cli.c runs
 * the startup checks, the core, --sync-once and the CLI commands the same
 * on every OS; this is the rest, chosen in Meson:
 *
 *   app_os_linux.c  the Display Mode Switcher (src/display/ over Wayland),
 *                   the single instance's raise listener, libmpv (hwdec
 *                   vaapi) and `display-modes`.
 *   app_os_win32.c  the Display Mode Switcher (src/display/ over Win32),
 *                   the window class and raise listener for single
 *                   instance, libmpv (hwdec d3d11va-copy) and
 *                   `display-modes`.
 *
 * Both open the window through app_window.c (bs_app_window_run), which is
 * the same on every OS: the dev aids from the environment, then the
 * Platform Loop (src/ui/).
 */
#ifndef BS_CLI_APP_OS_H
#define BS_CLI_APP_OS_H

#include <stdbool.h>

#include "core/core.h"
#include "core/paths.h"
#include "core/ports.h"

struct bs_artwork;
struct bs_art_store;

typedef struct bs_app_os bs_app_os;

/* What the window needs from cli.c. */
typedef struct bs_app_window {
    const char *font_dir;
    const char *cache_dir; /* saved GL programs go under it */
    bool bench; /* --bench */
    bool windowed; /* [ui] fullscreen = false: start in a normal window */
    double relock_ms; /* the config's longest re-lock hold; 0 no config */
    struct bs_artwork *artwork; /* may be NULL */
    const char *art_dir;
    struct bs_art_store *art_store; /* the art store (ticket 37b); may be NULL */
    /* Try again on the Error page: start over and return the new core
     * (closing `old`), or NULL to give up. */
    bs_core *(*restart)(void *ctx, bs_core *old);
    void *restart_ctx;
    /* With no core given: the core opening on another thread meanwhile,
     * and late startup news (bs_ui_options' await_core and poll_core). */
    bs_core *(*await_core)(void *ctx);
    bs_core *(*poll_core)(void *ctx, bs_core *current);
    void *core_ctx;
} bs_app_window;

/* Before the window: the Display adapter (whose backstop puts back a mode
 * a killed run left switched; with no marker it opens on its own thread
 * beside the window, display_port.h) and the raise listener. Never NULL. */
bs_app_os *bs_app_os_start(const bs_paths *paths);
/* Adds the OS's Player and Display ports to `ports` (NULL where there are
 * none). The Player loads its subtitle font from font_dir. */
void bs_app_os_add_ports(bs_app_os *os, const char *font_dir, bs_ports *ports);
/* Runs the window until it closes. 0, or 1 once the reason has been
 * logged and printed. `core` may be NULL when window->await_core gives it. */
int bs_app_os_run_window(bs_app_os *os, bs_core *core, const bs_app_window *window);
/* For app_os_*.c: runs the window (src/ui/) with this OS's Player and
 * Display adapter (either may be NULL). As bs_app_os_run_window. */
struct bs_mpv_player;
struct bs_display_adapter;
int bs_app_window_run(bs_core *core, const bs_app_window *window, struct bs_mpv_player *player,
                      struct bs_display_adapter *display);
/* The window is gone and the Resume Point saved: puts the display back,
 * stops taking raise requests and lets go of the single-instance lock,
 * before the teardown that can block on a hung Media Share. */
void bs_app_os_closing(bs_app_os *os);
/* After the core is closed. NULL is fine. */
void bs_app_os_free(bs_app_os *os);

/* `display-modes`: what the Display Mode Switcher sees, read-only. */
int bs_app_os_display_modes(const bs_paths *paths);

#endif
