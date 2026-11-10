/* The Win32 Display backend's pure rules (src/display/mode_rules.c): exact
 * rates from whole Hz and from CCD fractions, the mode list, picking a mode
 * for a rate, which devices are skipped, and naming. Runs on every OS; the
 * Win32 calls themselves are on the hardware checklist (W8). */
#include <string.h>

#include "../test.h"
#include "display/mode_rules.h"

static void test_whole_hz_rates_read_as_exact_rates(void)
{
    CHECK_INT(bs_display_legacy_mhz(23), 23976);
    CHECK_INT(bs_display_legacy_mhz(24), 24000);
    CHECK_INT(bs_display_legacy_mhz(25), 25000);
    CHECK_INT(bs_display_legacy_mhz(29), 29970);
    CHECK_INT(bs_display_legacy_mhz(30), 30000);
    CHECK_INT(bs_display_legacy_mhz(47), 47952);
    CHECK_INT(bs_display_legacy_mhz(50), 50000);
    CHECK_INT(bs_display_legacy_mhz(59), 59940);
    CHECK_INT(bs_display_legacy_mhz(60), 60000);
    CHECK_INT(bs_display_legacy_mhz(75), 75000);
    CHECK_INT(bs_display_legacy_mhz(119), 119880);
    CHECK_INT(bs_display_legacy_mhz(144), 144000);
    /* 0 and 1 mean "the hardware's default", not a rate. */
    CHECK_INT(bs_display_legacy_mhz(0), 0);
    CHECK_INT(bs_display_legacy_mhz(1), 0);
}

static void test_ccd_fractions_read_in_mhz(void)
{
    CHECK_INT(bs_display_rational_mhz(24000, 1001), 23976);
    CHECK_INT(bs_display_rational_mhz(60000, 1001), 59940);
    CHECK_INT(bs_display_rational_mhz(30000, 1001), 29970);
    CHECK_INT(bs_display_rational_mhz(60, 1), 60000);
    CHECK_INT(bs_display_rational_mhz(148500000, 2475000), 60000);
    CHECK_INT(bs_display_rational_mhz(1, 0), 0);
}

static void test_the_mode_list_has_no_duplicates_and_is_sorted(void)
{
    bs_display_os_mode modes[4];
    size_t n = 0;
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){1280, 720, 60000}));
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){1920, 1080, 60000}));
    CHECK(!bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){1920, 1080, 60000})); /* 16 and 32 bpp */
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){1920, 1080, 23976}));
    CHECK(!bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){1920, 1080, 0}));
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){1920, 1080, 59940}));
    CHECK(!bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){1920, 1080, 24000})); /* full */
    CHECK_INT((int)n, 4);
    bs_display_modes_sort(modes, n);
    CHECK_INT(modes[0].width, 1920);
    CHECK_INT(modes[0].refresh_mhz, 23976);
    CHECK_INT(modes[1].refresh_mhz, 59940);
    CHECK_INT(modes[2].refresh_mhz, 60000);
    CHECK_INT(modes[3].width, 1280);
}

/* winbox's KYREL-AVR: 1080p at six rates, no 25/50. */
static const bs_display_os_mode kyrel[] = {
    {1920, 1080, 23976}, {1920, 1080, 24000}, {1920, 1080, 29970}, {1920, 1080, 30000},
    {1920, 1080, 59940}, {1920, 1080, 60000}, {1280, 720, 60000},
};
#define KYREL_COUNT (sizeof kyrel / sizeof kyrel[0])

static int pick(int32_t w, int32_t h, int32_t mhz)
{
    return bs_display_modes_pick(kyrel, KYREL_COUNT, &(bs_display_os_mode){w, h, mhz});
}

static void test_each_rate_picks_its_exact_mode(void)
{
    CHECK_INT(pick(1920, 1080, 23976), 0);
    CHECK_INT(pick(1920, 1080, 24000), 1);
    CHECK_INT(pick(1920, 1080, 29970), 2);
    CHECK_INT(pick(1920, 1080, 30000), 3);
    CHECK_INT(pick(1920, 1080, 59940), 4);
    CHECK_INT(pick(1920, 1080, 60000), 5);
    CHECK_INT(pick(1280, 720, 60000), 6);
}

static void test_a_rate_the_display_lacks_picks_nothing(void)
{
    CHECK_INT(pick(1920, 1080, 25000), -1);
    CHECK_INT(pick(1920, 1080, 50000), -1);
    CHECK_INT(pick(3840, 2160, 24000), -1);
    /* Within 0.5%: a CCD rate a little off still finds its mode. */
    CHECK_INT(pick(1920, 1080, 59950), 4);
    CHECK_INT(pick(1920, 1080, 23980), 0);
}

static void test_mirror_and_virtual_devices_are_skipped(void)
{
    CHECK(!bs_display_device_is_virtual("\\\\.\\DISPLAY1", false, true, 60));
    CHECK(bs_display_device_is_virtual("\\\\.\\DISPLAYV1", false, true, 60));
    CHECK(bs_display_device_is_virtual("\\\\.\\displayv2", false, true, 60));
    CHECK(bs_display_device_is_virtual("\\\\.\\DISPLAY2", true, true, 60));  /* mirroring driver */
    CHECK(bs_display_device_is_virtual("\\\\.\\DISPLAY2", false, false, 60)); /* no CCD path */
    CHECK(bs_display_device_is_virtual("\\\\.\\DISPLAY2", false, true, 0));
    CHECK(bs_display_device_is_virtual("\\\\.\\DISPLAY2", false, true, 1));
}

static void test_a_display_is_named_by_its_friendly_name(void)
{
    char name[64];
    bs_display_device_name(name, sizeof name, "KYREL-AVR", "\\\\.\\DISPLAY1");
    CHECK_STR(name, "KYREL-AVR");
    bs_display_device_name(name, sizeof name, "", "\\\\.\\DISPLAY1");
    CHECK_STR(name, "\\\\.\\DISPLAY1");
    bs_display_device_name(name, sizeof name, NULL, "\\\\.\\DISPLAY2");
    CHECK_STR(name, "\\\\.\\DISPLAY2");
}

static void test_a_display_matches_its_name_or_device(void)
{
    CHECK(bs_display_device_matches("KYREL-AVR", "KYREL-AVR", "\\\\.\\DISPLAY1"));
    CHECK(bs_display_device_matches("kyrel-avr", "KYREL-AVR", "\\\\.\\DISPLAY1"));
    CHECK(bs_display_device_matches("\\\\.\\display1", "KYREL-AVR", "\\\\.\\DISPLAY1"));
    CHECK(!bs_display_device_matches("KYREL", "KYREL-AVR", "\\\\.\\DISPLAY1"));
    CHECK(!bs_display_device_matches("\\\\.\\DISPLAY10", "KYREL-AVR", "\\\\.\\DISPLAY1"));
}

static void test_a_switch_refused_behind_the_screensaver_says_so(void)
{
    char why[128] = "unchanged";
    CHECK(!bs_display_blocked_reason(why, sizeof why, false, "Default", "DISP_CHANGE_FAILED"));
    CHECK_STR(why, "unchanged"); /* the driver's reason stands */
    CHECK(!bs_display_blocked_reason(why, sizeof why, false, "default", "DISP_CHANGE_FAILED"));

    /* Mystify, not secure: it runs on the Default desktop. */
    CHECK(bs_display_blocked_reason(why, sizeof why, true, "Default", "DISP_CHANGE_FAILED"));
    CHECK_STR(why, "the screensaver is up, and Windows changes no modes behind it (DISP_CHANGE_FAILED)");
    CHECK(bs_display_blocked_reason(why, sizeof why, false, "Screen-saver", "DISP_CHANGE_FAILED"));
    CHECK(strstr(why, "screensaver") != NULL);

    CHECK(bs_display_blocked_reason(why, sizeof why, false, "Winlogon", "DISP_CHANGE_FAILED"));
    CHECK_STR(why, "the lock screen or another secure desktop is up, and Windows changes no modes behind it "
                   "(DISP_CHANGE_FAILED)");
    CHECK(bs_display_blocked_reason(why, sizeof why, false, NULL, "DISP_CHANGE_BADMODE"));
    CHECK(strstr(why, "secure desktop") != NULL && strstr(why, "(DISP_CHANGE_BADMODE)") != NULL);

    CHECK(bs_display_blocked_reason(why, sizeof why, false, "Kiosk", "DISP_CHANGE_FAILED"));
    CHECK_STR(why, "another desktop (Kiosk) is in front, and Windows changes no modes behind it (DISP_CHANGE_FAILED)");
}

static void test_a_blocked_reason_fits_the_answer(void)
{
    /* display_os.h's answer holds 128 bytes: the longest still ends. */
    char why[128];
    bs_display_blocked_reason(why, sizeof why, false, NULL, "DISP_CHANGE_NOTUPDATED");
    CHECK(strlen(why) < sizeof why - 1);
    CHECK(why[strlen(why) - 1] == ')');
}

int main(void)
{
    RUN(test_whole_hz_rates_read_as_exact_rates);
    RUN(test_ccd_fractions_read_in_mhz);
    RUN(test_the_mode_list_has_no_duplicates_and_is_sorted);
    RUN(test_each_rate_picks_its_exact_mode);
    RUN(test_a_rate_the_display_lacks_picks_nothing);
    RUN(test_mirror_and_virtual_devices_are_skipped);
    RUN(test_a_display_is_named_by_its_friendly_name);
    RUN(test_a_display_matches_its_name_or_device);
    RUN(test_a_switch_refused_behind_the_screensaver_says_so);
    RUN(test_a_blocked_reason_fits_the_answer);
    return test_report();
}
