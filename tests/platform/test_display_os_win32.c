/* The Win32 Display backend's gone/back reading (display_os_win32.c,
 * ticket 18) against the real Displays: Wine's one fake monitor, or the
 * PC's. With nothing plugged or unplugged, being told the Displays changed
 * (as on a mode switch's WM_DISPLAYCHANGE) queues nothing and wakes no
 * one. A real cable pull is the hardware checklist's (W15, W16). */
#include "../test.h"
#include "display/display_os.h"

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

int main(void)
{
    RUN(test_no_change_queues_nothing);
    return test_report();
}
