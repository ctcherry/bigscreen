/*
 * A plain launch's surroundings on Linux (app_os.h): the Display Mode
 * Switcher over Wayland, the single instance's raise listener
 * (platform/instance.h), libmpv, and the outputs `display-modes` lists.
 */
#include "cli/app_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/cli.h"
#include "core/log.h"
#include "core/util.h"
#include "display/display.h"
#include "platform/display_port.h"
#include "platform/instance.h"
#include "platform/switches.h"
#include "ui/mono.h"
#include "ui/player_mpv.h"

bs_app_os *bs_app_os_start(const bs_paths *paths)
{
    bs_app_os *os = bs_xcalloc(1, sizeof *os);
    double t0 = bs_mono_ms();
    /* The Display Mode Switcher first. It puts back a mode a killed run
     * left switched (ADR 0006's backstop): with a marker, here, before the
     * window; without one, it opens on its own thread beside the window and
     * the loop takes it over before the first frame. Dev:
     * $BIGSCREEN_OUTPUT names the output to switch. */
    os->display = bs_display_adapter_create_beside(paths->dirs.cache, bs_switch_text("BIGSCREEN_OUTPUT"));
    double t1 = bs_mono_ms();
    /* With the single-instance lock: second launches ask this window to
     * raise. The socket has listened since the lock was taken (in main,
     * before the fork), so a request that comes sooner waits in its
     * backlog; this starts the thread that takes them. */
    bs_instance_listen_start();
    BS_LOG_I("app", "display and instance, ms: the Display adapter %.1f, the raise listener %.1f", t1 - t0,
             bs_mono_ms() - t1);
    return os;
}

void bs_app_os_add_ports(bs_app_os *os, const char *font_dir, bs_ports *ports)
{
    /* libmpv starts on the first Play, inside the window (player_mpv.h),
     * decoding with VA-API zero-copy (ADR 0005). */
    os->player = bs_mpv_player_create(font_dir, "vaapi");
    ports->player = os->player ? bs_mpv_player_port(os->player) : NULL;
    ports->display = os->display ? bs_display_adapter_port(os->display) : NULL;
}

void bs_app_os_free(bs_app_os *os)
{
    if (!os)
        return;
    bs_mpv_player_destroy(os->player);
    bs_instance_listen_stop(); /* an early return left it running */
    bs_display_adapter_destroy(os->display); /* waits for a restore in flight */
    free(os);
}

/* `display-modes`' Displays (display_modes.c prints them): every output
 * the compositor lists, with its modes. */
void bs_app_os_list_displays(bs_display_listing *out)
{
    *out = (bs_display_listing){0};
    char *error = NULL;
    bs_display *d = bs_display_connect(NULL, &error);
    if (!d) {
        snprintf(out->error, sizeof out->error, "%s", error);
        free(error);
        return;
    }
    snprintf(out->backend, sizeof out->backend, "%s", bs_display_backend_label(d));
    bs_display_output chosen;
    bool have_chosen = bs_display_output_find(d, bs_switch_text("BIGSCREEN_OUTPUT"), &chosen);
    char chosen_name[BS_DISPLAY_NAME_MAX] = "";
    if (have_chosen)
        snprintf(chosen_name, sizeof chosen_name, "%s", chosen.name);
    size_t n = bs_display_output_count(d);
    for (size_t i = 0; i < n; i++) {
        bs_display_output o;
        if (!bs_display_output_at(d, i, &o))
            continue;
        bs_display_listed *l = bs_display_listing_add(out, o.modes, o.mode_count);
        int len = snprintf(l->heading, sizeof l->heading, "%s%s%s%s, %s", o.name[0] ? o.name : "(unnamed)",
                           o.description[0] ? " (" : "", o.description, o.description[0] ? ")" : "",
                           o.enabled ? "enabled" : "disabled");
        if (o.has_priority && len > 0 && (size_t)len < sizeof l->heading)
            snprintf(l->heading + len, sizeof l->heading - (size_t)len, ", priority %u", o.priority);
        l->chosen = have_chosen && strcmp(o.name, chosen_name) == 0;
        l->current = o.current;
        if (o.current >= 0)
            l->now = o.modes[o.current];
    }
    if (!n)
        snprintf(out->notes[0], sizeof out->notes[0], "No outputs listed.");
    if (bs_display_backend_of(d) == BS_DISPLAY_BACKEND_NONE)
        snprintf(out->notes[1], sizeof out->notes[1],
                 "This compositor can't switch modes: bigscreen plays at the current rate.");
    bs_display_disconnect(d);
}
