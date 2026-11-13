/*
 * What a plain launch does the same on every OS (app_os.h): the window,
 * with the dev aids from the environment, then the Platform Loop
 * (src/ui/); and the closing order's "put the Display back".
 */
#include "cli/app_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/cli.h"
#include "core/log.h"
#include "platform/display_port.h"
#include "platform/instance.h"
#include "ui/ui.h"

/* [ui] fullscreen = false starts in a normal window (F toggles, ticket 34).
 * Dev aids come from the environment:
 * BIGSCREEN_WINDOWED=1 (a normal window, whatever the config says), BIGSCREEN_SCREENSHOT=<file.png>,
 * BIGSCREEN_ACTIONS=<down,right,...>, BIGSCREEN_SCREENSHOT_DELAY_MS=<ms>,
 * BIGSCREEN_WINDOW_SIZE=<w>x<h> (a fixed-size window of that many
 * framebuffer pixels, e.g. 1920x1080 for a true 16:9 frame; implies
 * BIGSCREEN_WINDOWED, and the window manager can't maximise or tile it). */
int bs_app_os_run_window(bs_app_os *os, bs_core *core, const bs_app_window *win)
{
    struct bs_mpv_player *player = os->player;
    struct bs_display_adapter *display = os->display;
    const char *windowed = getenv("BIGSCREEN_WINDOWED");
    const char *delay = getenv("BIGSCREEN_SCREENSHOT_DELAY_MS");
    bs_ui_options ui = {
        .font_dir = win->font_dir,
        .cache_dir = win->cache_dir,
        .windowed = win->windowed || (windowed && windowed[0] && strcmp(windowed, "0") != 0),
        .bench = win->bench,
        .relock_ms = win->relock_ms,
        .screenshot_path = getenv("BIGSCREEN_SCREENSHOT"),
        .actions = getenv("BIGSCREEN_ACTIONS"),
        .screenshot_delay_ms = delay && delay[0] ? atof(delay) : -1,
        .artwork = win->artwork,
        .art_dir = win->art_dir,
        .art_store = win->art_store,
        .player = player,
        .restart = win->restart,
        .restart_ctx = win->restart_ctx,
        .display = display,
        .await_core = win->await_core,
        .poll_core = win->poll_core,
        .core_ctx = win->core_ctx,
    };
    if (ui.screenshot_path && !ui.screenshot_path[0])
        ui.screenshot_path = NULL;
    const char *size = getenv("BIGSCREEN_WINDOW_SIZE");
    if (size && size[0]) {
        int w = 0, h = 0;
        char tail;
        if (sscanf(size, "%dx%d%c", &w, &h, &tail) == 2 && w >= 64 && h >= 64 && w <= 16384 && h <= 16384) {
            ui.window_w = w;
            ui.window_h = h;
            ui.windowed = true;
        } else {
            BS_LOG_W("app", "BIGSCREEN_WINDOW_SIZE=%s is not <width>x<height> in pixels; ignored", size);
        }
    }
    char *error = NULL;
    int rc = bs_ui_run(core, &ui, &error) == 0 ? BS_EXIT_OK : BS_EXIT_FAILED;
    if (error) {
        BS_LOG_E("app", "%s", error);
        printf("%s\n", error);
        free(error);
    }
    return rc;
}

/* The closing order's "put the Display back" (bs_instance_closing). */
static void put_display_back(void *display)
{
    bs_display_adapter_settle(display);
    BS_LOG_D("app", "closing: the Display put back, letting go of the single-instance lock");
}

void bs_app_os_closing(bs_app_os *os) { bs_instance_closing(put_display_back, os->display); }
