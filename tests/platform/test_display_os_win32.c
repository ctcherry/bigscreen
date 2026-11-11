/* The Win32 Display backend's gone/back reading (display_os_win32.c,
 * ticket 18) against the real Displays: Wine's one fake monitor, or the
 * PC's. With nothing plugged or unplugged, being told the Displays changed
 * (as on a mode switch's WM_DISPLAYCHANGE) queues nothing and wakes no
 * one. A real cable pull is the hardware checklist's (W15, W16). The
 * names-only read (ticket 32) agrees with the full one, without modes. */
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

int main(void)
{
    RUN(test_no_change_queues_nothing);
    RUN(test_the_names_read_matches_the_full_one);
    return test_report();
}
