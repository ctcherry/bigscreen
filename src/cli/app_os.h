/*
 * What a plain launch has around the core, per OS (ADR 0012). cli.c runs
 * the startup checks, the core, --sync-once and the CLI commands the same
 * on every OS; this is the rest, chosen in Meson:
 *
 *   app_os_linux.c  the Display Mode Switcher (src/display/ over Wayland),
 *                   the single instance's raise listener, libmpv (hwdec
 *                   vaapi) and the Displays `display-modes` lists.
 *   app_os_win32.c  the Display Mode Switcher (src/display/ over Win32),
 *                   the window class and raise listener for single
 *                   instance, libmpv (hwdec d3d11va-copy) and the Displays
 *                   `display-modes` lists.
 *
 * What is the same on every OS is written once: app_window.c opens the
 * window (the dev aids from the environment, then the Platform Loop,
 * src/ui/) and runs the closing order, and display_modes.c prints
 * `display-modes` (XC-12).
 */
#ifndef BS_CLI_APP_OS_H
#define BS_CLI_APP_OS_H

#include <stdbool.h>

#include "core/core.h"
#include "core/paths.h"
#include "core/ports.h"
#include "display/mode_pick.h"

struct bs_artwork;
struct bs_art_store;
struct bs_mpv_player;
struct bs_display_adapter;

typedef struct bs_app_os bs_app_os;

/* What a plain launch keeps around the core: the same on every OS, so the
 * closing order and the window are written once (app_window.c). Made by
 * bs_app_os_start. */
struct bs_app_os {
    struct bs_display_adapter *display; /* NULL: none */
    struct bs_mpv_player *player;       /* NULL: none */
};

/* What the window needs from cli.c. */
typedef struct bs_app_window {
    const char *font_dir;
    const char *cache_dir; /* saved GL programs go under it */
    bool bench; /* --bench */
    bool windowed; /* [ui] fullscreen = false: start in a normal window */
    double relock_ms; /* the config's longest re-lock hold; 0 no config */
    bool hdr_output;  /* [playback] hdr_output */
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
/* The window is gone and the Resume Point saved: puts the display back,
 * stops taking raise requests and lets go of the single-instance lock,
 * before the teardown that can block on a hung Media Share. */
void bs_app_os_closing(bs_app_os *os);
/* After the core is closed. NULL is fine. */
void bs_app_os_free(bs_app_os *os);

/* ---- `display-modes` (display_modes.c over app_os_*.c) ---------------------- */

/* One Display as `display-modes` lists it. */
typedef struct bs_display_listed {
    char heading[320];        /* the Display as this OS names and describes it */
    bool chosen;              /* the one bigscreen switches */
    bs_display_os_mode *modes; /* malloc'd (bs_display_listing_add) */
    size_t mode_count;
    int current;              /* into modes, -1 = not listed */
    bs_display_os_mode now;   /* its size now, for the rates it can switch to; 0 = none */
} bs_display_listed;

typedef struct bs_display_listing {
    char error[512];   /* set: nothing to list (no compositor to reach) */
    char backend[160]; /* how this OS switches modes */
    bs_display_listed *items;
    size_t count;
    char notes[2][160]; /* closing sentences, "" for none */
} bs_display_listing;

/* Per OS: the Displays and their modes now, read-only. */
void bs_app_os_list_displays(bs_display_listing *out);
/* Appends a Display with a copy of its modes. */
bs_display_listed *bs_display_listing_add(bs_display_listing *list, const bs_display_os_mode *modes, size_t count);
void bs_display_listing_free(bs_display_listing *list);

/* `display-modes`: prints the listing, the rates the chosen Display can
 * switch to and the leftover marker, which it reports on every path. 0, or
 * 1 when there was nothing to list. */
int bs_cli_display_modes(const bs_paths *paths);

#endif
