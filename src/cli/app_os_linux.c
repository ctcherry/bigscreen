/*
 * A plain launch's surroundings on Linux (app_os.h): the Display Mode
 * Switcher over Wayland, the raise listener on the Supervisor's socket,
 * libmpv and the SDL window, and `display-modes`.
 */
#include "cli/app_os.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/cli.h"
#include "cli/supervisor.h"
#include "core/log.h"
#include "core/util.h"
#include "display/display.h"
#include "display/marker.h"
#include "platform/display_port.h"
#include "platform/raise_listener.h"
#include "ui/player_mpv.h"
#include "ui/ui.h"

struct bs_app_os {
    bs_display_adapter *display;
    bs_raise_listener *raise;
    bs_mpv_player *player;
};

bs_app_os *bs_app_os_start(const bs_paths *paths)
{
    bs_app_os *os = bs_xcalloc(1, sizeof *os);
    /* The Display Mode Switcher first: it puts back a mode a killed run
     * left switched (ADR 0006's backstop), even before the checks. Dev:
     * $BIGSCREEN_OUTPUT names the output to switch. */
    os->display = bs_display_adapter_create(paths->dirs.cache, getenv("BIGSCREEN_OUTPUT"));
    /* Under the Supervisor: second launches ask this window to raise. */
    os->raise = bs_raise_listener_start(bs_supervisor_listen_fd());
    return os;
}

void bs_app_os_add_ports(bs_app_os *os, const char *font_dir, bs_ports *ports)
{
    /* libmpv starts on the first Play, inside the window (player_mpv.h). */
    os->player = bs_mpv_player_create(font_dir);
    ports->player = os->player ? bs_mpv_player_port(os->player) : NULL;
    ports->display = os->display ? bs_display_adapter_port(os->display) : NULL;
}

/* The window and its loop. Dev aids come from the environment:
 * BIGSCREEN_WINDOWED=1, BIGSCREEN_SCREENSHOT=<file.png>,
 * BIGSCREEN_ACTIONS=<down,right,...>, BIGSCREEN_SCREENSHOT_DELAY_MS=<ms>,
 * BIGSCREEN_WINDOW_SIZE=<w>x<h> (a fixed-size window of that many
 * framebuffer pixels, e.g. 1920x1080 for a true 16:9 frame; implies
 * BIGSCREEN_WINDOWED, and the window manager can't maximise or tile it). */
int bs_app_os_run_window(bs_app_os *os, bs_core *core, const bs_app_window *win)
{
    const char *windowed = getenv("BIGSCREEN_WINDOWED");
    const char *delay = getenv("BIGSCREEN_SCREENSHOT_DELAY_MS");
    bs_ui_options ui = {
        .font_dir = win->font_dir,
        .windowed = windowed && windowed[0] && strcmp(windowed, "0") != 0,
        .bench = win->bench,
        .screenshot_path = getenv("BIGSCREEN_SCREENSHOT"),
        .actions = getenv("BIGSCREEN_ACTIONS"),
        .screenshot_delay_ms = delay && delay[0] ? atof(delay) : -1,
        .artwork = win->artwork,
        .art_dir = win->art_dir,
        .player = os->player,
        .restart = win->restart,
        .restart_ctx = win->restart_ctx,
        .display = os->display,
        .raise = os->raise,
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

void bs_app_os_closing(bs_app_os *os)
{
    bs_display_adapter_settle(os->display);
    bs_raise_listener_stop(os->raise);
    os->raise = NULL;
    BS_LOG_D("app", "closing: display put back, letting go of the lock and socket");
    bs_supervisor_closing();
}

void bs_app_os_free(bs_app_os *os)
{
    if (!os)
        return;
    bs_mpv_player_destroy(os->player);
    bs_raise_listener_stop(os->raise); /* an early return left it running */
    bs_display_adapter_destroy(os->display); /* waits for a restore in flight */
    free(os);
}

/* `display-modes`: what the Display Mode Switcher sees, read-only. For
 * checking a machine (linuxbox) before and after a switch. */
int bs_app_os_display_modes(const bs_paths *paths)
{
    char *error = NULL;
    bs_display *d = bs_display_connect(NULL, &error);
    if (!d) {
        printf("bigscreen %s: no refresh-rate switching.\n", error);
        free(error);
        return BS_EXIT_FAILED;
    }
    printf("Output management: %s\n", bs_display_backend_label(d));
    const char *wanted = getenv("BIGSCREEN_OUTPUT");
    bs_display_output chosen;
    bool have_chosen = bs_display_output_find(d, wanted, &chosen);
    char chosen_name[BS_DISPLAY_NAME_MAX] = "";
    if (have_chosen)
        snprintf(chosen_name, sizeof chosen_name, "%s", chosen.name);
    size_t n = bs_display_output_count(d);
    for (size_t i = 0; i < n; i++) {
        bs_display_output o;
        if (!bs_display_output_at(d, i, &o))
            continue;
        bool is_chosen = have_chosen && strcmp(o.name, chosen_name) == 0;
        printf("\n%s%s%s%s, %s", o.name[0] ? o.name : "(unnamed)", o.description[0] ? " (" : "", o.description,
               o.description[0] ? ")" : "", o.enabled ? "enabled" : "disabled");
        if (o.has_priority)
            printf(", priority %u", o.priority);
        printf("%s\n", is_chosen ? ": bigscreen switches this one" : "");
        for (size_t m = 0; m < o.mode_count; m++) {
            const bs_display_mode_info *mi = &o.modes[m];
            printf("  %5d x %-5d @ %8.3f Hz%s%s\n", (int)mi->width, (int)mi->height, mi->refresh_mhz / 1000.0,
                   (int)m == o.current ? "  current" : "", mi->preferred ? "  preferred" : "");
        }
        if (is_chosen && o.current >= 0) {
            const bs_display_mode_info *cur = &o.modes[o.current];
            static const struct {
                const char *label;
                int32_t mhz;
            } rates[] = {{"23.976", 23976}, {"24", 24000}, {"25", 25000}, {"29.97", 29970},
                         {"50", 50000},     {"59.94", 59940}, {"60", 60000}};
            printf("  Rates bigscreen can switch to at %dx%d:", (int)cur->width, (int)cur->height);
            for (size_t r = 0; r < sizeof rates / sizeof rates[0]; r++) {
                int k = bs_display_pick_mode(o.modes, o.mode_count, cur->width, cur->height, rates[r].mhz);
                printf(" %s %s", rates[r].label, k >= 0 ? "yes" : "no");
                if (r + 1 < sizeof rates / sizeof rates[0])
                    putchar(',');
            }
            putchar('\n');
        }
    }
    if (!n)
        printf("\nNo outputs listed.\n");
    if (bs_display_backend_of(d) == BS_DISPLAY_BACKEND_NONE)
        printf("\nThis compositor can't switch modes: bigscreen plays at the current rate.\n");
    char *marker = bs_display_marker_path(paths->dirs.cache);
    bs_display_marker mk;
    int err = bs_display_marker_read(marker, &mk);
    if (err == ENOENT)
        printf("\nDisplay-mode marker: none (%s)\n", marker);
    else if (err)
        printf("\nDisplay-mode marker: %s is unreadable (%s); the next start deletes it\n", marker, strerror(err));
    else
        printf("\nDisplay-mode marker: %s, put %s back to %dx%d@%.3f Hz. bigscreen restores it when it exits, "
               "or at the next start.\n",
               marker, mk.display[0] ? mk.display : "the default output", (int)mk.width, (int)mk.height,
               mk.refresh_mhz / 1000.0);
    free(marker);
    bs_display_disconnect(d);
    return BS_EXIT_OK;
}
