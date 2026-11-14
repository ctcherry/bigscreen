/* The Win32 Display backend's gone/back reading (display_os_win32.c,
 * ticket 18) against the real Displays: Wine's one fake monitor, or the
 * PC's. With nothing plugged or unplugged, being told the Displays changed
 * (as on a mode switch's WM_DISPLAYCHANGE) queues nothing and wakes no
 * one. A real cable pull is the hardware checklist's (W15, W16). The
 * names-only read (ticket 32) agrees with the full one, without modes. */
#include <stdio.h>
#include <string.h>

#include "../test.h"
#include "display/display_os.h"
#include "display/display_win32.h"

static int wakes;
static void wake(void) { wakes++; }

static void test_no_change_queues_nothing(void)
{
    bs_display_answers q = {0};
    char *error = NULL;
    bs_display_os *os = bs_display_os_open(&q, &error);
    CHECK(os != NULL);
    if (!os)
        return;
    bs_display_os_set_wake(os, wake);
    bs_display_os_displays_changed(os);
    bs_display_os_displays_changed(os);
    CHECK_INT((int)q.count, 0);
    CHECK_INT(wakes, 0);
    bs_display_os_close(os);
}

static void test_the_names_read_matches_the_full_one(void)
{
    bs_display_win32_list full, names;
    bs_display_win32_list_read(&full);
    bs_display_win32_list_read_names(&names);
    CHECK(full.count > 0);
    CHECK_INT((int)names.count, (int)full.count);
    for (size_t i = 0; i < full.count && i < names.count; i++) {
        CHECK_STR(names.items[i].name, full.items[i].name);
        CHECK_STR(names.items[i].device, full.items[i].device);
        CHECK_INT(names.items[i].current.width, full.items[i].current.width);
        CHECK_INT(names.items[i].current.refresh_mhz, full.items[i].current.refresh_mhz);
        CHECK(full.items[i].mode_count > 0);
        CHECK_INT((int)names.items[i].mode_count, 0);
    }
    /* The backend's current mode comes from the names read. */
    bs_display_answers q = {0};
    char *error = NULL;
    bs_display_os *os = bs_display_os_open(&q, &error);
    bs_display_os_info info;
    CHECK(os && bs_display_os_current_mode(os, NULL, &info));
    if (os && full.count) {
        bs_display_os_mode pick;
        /* find_mode still reads the modes: the current one is found. */
        CHECK(bs_display_os_find_mode(os, NULL, &info.current, &pick));
    }
    bs_display_os_close(os);
    bs_display_win32_list_free(&names);
    bs_display_win32_list_free(&full);
}

static void lower_ascii(char *s)
{
    for (; *s; s++)
        if (*s >= 'A' && *s <= 'Z')
            *s = (char)(*s - 'A' + 'a');
}

/* Codex PX-3: the backend's id for a Display is its device, its name the
 * friendly name; the name and the device in another case find the same
 * id, so the adapter can resolve BIGSCREEN_OUTPUT once and keep the id. */
static void test_the_id_is_the_device_and_aliases_find_it(void)
{
    bs_display_win32_list names;
    bs_display_win32_list_read_names(&names);
    const bs_display_win32 *d = bs_display_win32_find(&names, NULL);
    bs_display_answers q = {0};
    char *error = NULL;
    bs_display_os *os = bs_display_os_open(&q, &error);
    bs_display_os_info info;
    CHECK(d && os && bs_display_os_current_mode(os, NULL, &info));
    if (d && os) {
        CHECK_STR(info.id, d->device);
        CHECK_STR(info.name, d->name);
        char alias[BS_DISPLAY_NAME_MAX];
        snprintf(alias, sizeof alias, "%s", d->name);
        lower_ascii(alias);
        bs_display_os_info by_name = {0};
        CHECK(bs_display_os_current_mode(os, alias, &by_name));
        CHECK_STR(by_name.id, d->device);
        snprintf(alias, sizeof alias, "%s", d->device);
        lower_ascii(alias);
        bs_display_os_info by_device = {0};
        CHECK(bs_display_os_current_mode(os, alias, &by_device));
        CHECK_STR(by_device.id, d->device);
    }
    bs_display_os_close(os);
    bs_display_win32_list_free(&names);
}

/* Codex PX-3: two Displays with one friendly name. Each device finds its
 * own; the name finds the first; a device is never shadowed by another
 * Display's name. */
static void test_find_tells_two_displays_of_one_name_apart(void)
{
    bs_display_win32 items[2] = {{.name = "SONY TV", .device = "\\\\.\\DISPLAY1"},
                                 {.name = "SONY TV", .device = "\\\\.\\DISPLAY2"}};
    bs_display_win32_list list = {.items = items, .count = 2};
    CHECK(bs_display_win32_find(&list, "\\\\.\\DISPLAY2") == &items[1]);
    CHECK(bs_display_win32_find(&list, "\\\\.\\display1") == &items[0]);
    CHECK(bs_display_win32_find(&list, "sony tv") == &items[0]);
    CHECK(bs_display_win32_find(&list, "SONY") == NULL);
    snprintf(items[0].name, sizeof items[0].name, "\\\\.\\DISPLAY2");
    CHECK(bs_display_win32_find(&list, "\\\\.\\DISPLAY2") == &items[1]);
}

int main(void)
{
    RUN(test_no_change_queues_nothing);
    RUN(test_the_names_read_matches_the_full_one);
    RUN(test_the_id_is_the_device_and_aliases_find_it);
    RUN(test_find_tells_two_displays_of_one_name_apart);
    return test_report();
}
