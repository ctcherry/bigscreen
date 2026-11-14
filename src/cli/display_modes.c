/*
 * `display-modes`, the same on every OS (DC-12, XC-12): what the Display
 * Mode Switcher sees, read-only, for checking a machine (linuxbox over
 * SSH, winbox) before and after a switch. Each OS lists its Displays
 * (bs_app_os_list_displays, app_os_*.c); this prints them, the rates
 * bigscreen can switch the chosen one to (by the backends' own pick,
 * display/mode_pick.h), and the leftover marker, which it reports on every
 * path, even when there is no compositor to reach.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/app_os.h"
#include "cli/cli.h"
#include "core/util.h"
#include "display/marker.h"
#include "platform/platform.h"

/* The common film and video rates. */
static const struct {
    const char *label;
    int32_t mhz;
} rates[] = {{"23.976", 23976}, {"24", 24000}, {"25", 25000}, {"29.97", 29970},
             {"50", 50000},     {"59.94", 59940}, {"60", 60000}};

static void print_display(const bs_display_listed *d)
{
    printf("\n%s%s\n", d->heading, d->chosen ? ": bigscreen switches this one" : "");
    for (size_t m = 0; m < d->mode_count; m++) {
        const bs_display_os_mode *mi = &d->modes[m];
        printf("  %5d x %-5d @ %8.3f Hz%s%s%s\n", (int)mi->width, (int)mi->height, mi->refresh_mhz / 1000.0,
               (int)m == d->current ? "  current" : "", mi->preferred ? "  preferred" : "",
               mi->interlaced ? "  interlaced" : "");
    }
    if (!d->chosen || d->now.width <= 0)
        return;
    printf("  Rates bigscreen can switch to at %dx%d:", (int)d->now.width, (int)d->now.height);
    size_t n = sizeof rates / sizeof rates[0];
    for (size_t r = 0; r < n; r++) {
        bs_display_os_mode want = {.width = d->now.width, .height = d->now.height, .refresh_mhz = rates[r].mhz};
        int k = bs_display_modes_pick(d->modes, d->mode_count, &want);
        printf(" %s %s%s", rates[r].label, k >= 0 ? "yes" : "no", r + 1 < n ? "," : "");
    }
    putchar('\n');
}

static void print_marker(const bs_paths *paths)
{
    char *marker = bs_display_marker_path(paths->dirs.cache);
    char *shown = bs_path_display(bs_host_fs()->path_style, marker);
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
}

int bs_cli_display_modes(const bs_paths *paths)
{
    bs_display_listing list;
    bs_app_os_list_displays(&list);
    int rc = BS_EXIT_OK;
    if (list.error[0]) {
        printf("bigscreen %s: no refresh-rate switching.\n", list.error);
        rc = BS_EXIT_FAILED;
    } else {
        printf("Output management: %s\n", list.backend);
        for (size_t i = 0; i < list.count; i++)
            print_display(&list.items[i]);
        for (size_t i = 0; i < sizeof list.notes / sizeof list.notes[0]; i++)
            if (list.notes[i][0])
                printf("\n%s\n", list.notes[i]);
    }
    bs_display_listing_free(&list);
    print_marker(paths);
    return rc;
}

bs_display_listed *bs_display_listing_add(bs_display_listing *list, const bs_display_os_mode *modes, size_t count)
{
    list->items = bs_xrealloc(list->items, (list->count + 1) * sizeof *list->items);
    bs_display_listed *d = &list->items[list->count++];
    *d = (bs_display_listed){.current = -1};
    if (count) {
        d->modes = bs_xmalloc(count * sizeof *modes);
        memcpy(d->modes, modes, count * sizeof *modes);
        d->mode_count = count;
    }
    return d;
}

void bs_display_listing_free(bs_display_listing *list)
{
    for (size_t i = 0; i < list->count; i++)
        free(list->items[i].modes);
    free(list->items);
    list->items = NULL;
    list->count = 0;
}
