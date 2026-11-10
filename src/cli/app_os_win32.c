/*
 * A plain launch's surroundings on Windows (app_os.h): the Display Mode
 * Switcher over the Win32 backend (src/display/display_win32.h) and
 * `display-modes`. The window and libmpv come with ticket 15 and single
 * instance with ticket 12. Until then a launch puts back a Display a
 * killed run left switched, runs the startup checks and opens the core as
 * on Linux, then says the window isn't in this build yet and exits 1 (the
 * same "couldn't open its window" ending as Linux with no display).
 */
#include "cli/app_os.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/cli.h"
#include "core/log.h"
#include "core/util.h"
#include "display/display_win32.h"
#include "display/marker.h"
#include "display/mode_rules.h"
#include "platform/display_port.h"

struct bs_app_os {
    bs_display_adapter *display;
};

bs_app_os *bs_app_os_start(const bs_paths *paths)
{
    bs_app_os *os = bs_xcalloc(1, sizeof *os);
    /* The Display Mode Switcher first: it puts back a mode a killed run
     * left switched (the backstop, ADR 0011), even before the checks. Dev:
     * $BIGSCREEN_OUTPUT names the Display to switch. */
    os->display = bs_display_adapter_create(paths->dirs.cache, getenv("BIGSCREEN_OUTPUT"));
    return os;
}

void bs_app_os_add_ports(bs_app_os *os, const char *font_dir, bs_ports *ports)
{
    (void)font_dir;
    ports->player = NULL;
    ports->display = os->display ? bs_display_adapter_port(os->display) : NULL;
}

int bs_app_os_run_window(bs_app_os *os, bs_core *core, const bs_app_window *window)
{
    (void)os;
    (void)core;
    (void)window;
    const char *msg = "bigscreen couldn't open its window: the window isn't available in this Windows build yet. "
                      "The commands (--check, --check --files, paths, keys, display-modes) work.";
    BS_LOG_E("app", "%s", msg);
    printf("%s\n", msg);
    return BS_EXIT_FAILED;
}

void bs_app_os_closing(bs_app_os *os)
{
    bs_display_adapter_settle(os->display);
    BS_LOG_D("app", "closing: display put back");
}

void bs_app_os_free(bs_app_os *os)
{
    if (!os)
        return;
    bs_display_adapter_destroy(os->display); /* puts back a mode still switched */
    free(os);
}

/* `display-modes`: what the Display Mode Switcher sees, read-only. For
 * checking a machine (winbox) before and after a switch. */
int bs_app_os_display_modes(const bs_paths *paths)
{
    printf("Output management: Windows (ChangeDisplaySettingsExW, exact rates from QueryDisplayConfig)\n");
    bs_display_win32_list list;
    bs_display_win32_list_read(&list);
    /* Until the window opens, the default is the primary Display: the one
     * it opens on. */
    const bs_display_win32 *chosen = bs_display_win32_find(&list, getenv("BIGSCREEN_OUTPUT"));
    for (size_t i = 0; i < list.count; i++) {
        const bs_display_win32 *d = &list.items[i];
        bool is_chosen = d == chosen;
        printf("\n%s (%s on %s)%s, now %dx%d @ %.3f Hz%s\n", d->name, d->device, d->adapter,
               d->primary ? ", primary" : "", (int)d->current.width, (int)d->current.height,
               d->current.refresh_mhz / 1000.0, is_chosen ? ": bigscreen switches this one" : "");
        for (size_t m = 0; m < d->mode_count; m++) {
            const bs_display_os_mode *mi = &d->modes[m];
            printf("  %5d x %-5d @ %8.3f Hz%s\n", (int)mi->width, (int)mi->height, mi->refresh_mhz / 1000.0,
                   (int)m == d->current_index ? "  current" : "");
        }
        if (is_chosen) {
            static const struct {
                const char *label;
                int32_t mhz;
            } rates[] = {{"23.976", 23976}, {"24", 24000}, {"25", 25000}, {"29.97", 29970},
                         {"50", 50000},     {"59.94", 59940}, {"60", 60000}};
            printf("  Rates bigscreen can switch to at %dx%d:", (int)d->current.width, (int)d->current.height);
            for (size_t r = 0; r < sizeof rates / sizeof rates[0]; r++) {
                bs_display_os_mode want = {d->current.width, d->current.height, rates[r].mhz};
                int k = bs_display_modes_pick(d->modes, d->mode_count, &want);
                printf(" %s %s", rates[r].label, k >= 0 ? "yes" : "no");
                if (r + 1 < sizeof rates / sizeof rates[0])
                    putchar(',');
            }
            putchar('\n');
        }
    }
    if (!list.count)
        printf("\nNo Displays listed: bigscreen plays at the current rate.\n");
    else if (!chosen)
        printf("\nNo Display called \"%s\" (BIGSCREEN_OUTPUT).\n", getenv("BIGSCREEN_OUTPUT"));
    bs_display_win32_list_free(&list);

    char *marker = bs_display_marker_path(paths->dirs.cache);
    char *shown = bs_path_display(BS_PATH_WINDOWS, marker);
    bs_display_marker mk;
    int err = bs_display_marker_read(marker, &mk);
    if (err == ENOENT)
        printf("\nDisplay-mode marker: none (%s)\n", shown);
    else if (err)
        printf("\nDisplay-mode marker: %s is unreadable (%s); the next start deletes it\n", shown, strerror(err));
    else
        printf("\nDisplay-mode marker: %s, put %s back to %dx%d@%.3f Hz. bigscreen restores it when it exits, "
               "or at the next start.\n",
               shown, mk.display[0] ? mk.display : "the default Display", (int)mk.width, (int)mk.height,
               mk.refresh_mhz / 1000.0);
    free(shown);
    free(marker);
    return BS_EXIT_OK;
}
