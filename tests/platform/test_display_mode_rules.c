/* The Win32 Display backend's pure rules (src/display/mode_rules.c): exact
 * rates from whole Hz and from CCD fractions, the mode list, which devices
 * are skipped, and naming; and the pick both backends share
 * (src/display/mode_pick.c). Runs on every OS; the
 * Win32 calls themselves are on the hardware checklist (W8). */
#include <stdio.h>
#include <string.h>

#include "../test.h"
#include "display/mode_pick.h"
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
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){.width = 1280, .height = 720, .refresh_mhz = 60000}));
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){.width = 1920, .height = 1080, .refresh_mhz = 60000}));
    CHECK(!bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){.width = 1920, .height = 1080, .refresh_mhz = 60000})); /* 16 and 32 bpp */
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){.width = 1920, .height = 1080, .refresh_mhz = 23976}));
    CHECK(!bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){.width = 1920, .height = 1080, .refresh_mhz = 0}));
    CHECK(bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){.width = 1920, .height = 1080, .refresh_mhz = 59940}));
    CHECK(!bs_display_modes_add(modes, &n, 4, &(bs_display_os_mode){.width = 1920, .height = 1080, .refresh_mhz = 24000})); /* full */
    CHECK_INT((int)n, 4);
    bs_display_modes_sort(modes, n);
    CHECK_INT(modes[0].width, 1920);
    CHECK_INT(modes[0].refresh_mhz, 23976);
    CHECK_INT(modes[1].refresh_mhz, 59940);
    CHECK_INT(modes[2].refresh_mhz, 60000);
    CHECK_INT(modes[3].width, 1280);
}

/* ---- Picking a mode (mode_pick.c, DC-13) --------------------------------------
 *
 * The one rule both backends and `display-modes` use: same size, the
 * nearest rate within 0.5%, a tie going to the compositor's preferred mode,
 * else the first; a progressive mode before an interlaced one at any
 * distance (DC-9). One table: each row is a Display's modes, the size and
 * rate asked for, and the index that must come back. */

/* linuxbox's 4K TV as KWin lists it (the first is preferred). */
static const bs_display_os_mode linuxbox[] = {
    {.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = true, .interlaced = false},  {.width = 3840, .height = 2160, .refresh_mhz = 59940, .preferred = false, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 50000, .preferred = false, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 30000, .preferred = false, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 29970, .preferred = false, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 25000, .preferred = false, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 24000, .preferred = false, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false},
    {.width = 1920, .height = 1080, .refresh_mhz = 60000, .preferred = false, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 23976, .preferred = false, .interlaced = false},
};
/* winbox's KYREL-AVR: 1080p at six rates, no 25/50 (Windows marks no
 * mode preferred). */
static const bs_display_os_mode kyrel[] = {
    {.width = 1920, .height = 1080, .refresh_mhz = 23976, .preferred = false, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 24000, .preferred = false, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 29970, .preferred = false, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 30000, .preferred = false, .interlaced = false},
    {.width = 1920, .height = 1080, .refresh_mhz = 59940, .preferred = false, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 60000, .preferred = false, .interlaced = false}, {.width = 1280, .height = 720, .refresh_mhz = 60000, .preferred = false, .interlaced = false},
};
/* A panel whose rates are a little off. */
static const bs_display_os_mode panel[] = {{.width = 3840, .height = 2160, .refresh_mhz = 59997, .preferred = true, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 59963, .preferred = false, .interlaced = false}};
/* No film mode but 24: 23.976 is 0.1% off it. */
static const bs_display_os_mode no_film[] = {{.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = true, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 24000, .preferred = false, .interlaced = false}};
/* A variable-rate mode never matches. */
static const bs_display_os_mode variable[] = {{.width = 3840, .height = 2160, .refresh_mhz = 0, .preferred = false, .interlaced = false}};
/* Two modes equally near 23.976: the preferred one wins wherever it is,
 * and with none preferred the first does. */
static const bs_display_os_mode tie_preferred_second[] = {{.width = 3840, .height = 2160, .refresh_mhz = 24024, .preferred = false, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 23928, .preferred = true, .interlaced = false}};
static const bs_display_os_mode tie_none_preferred[] = {{.width = 3840, .height = 2160, .refresh_mhz = 24024, .preferred = false, .interlaced = false}, {.width = 3840, .height = 2160, .refresh_mhz = 23928, .preferred = false, .interlaced = false}};

/* DC-9: 1080i50 and 1080p50 (or 1080p at 49.95) have one size and nearly
 * one rate; the progressive one is taken, nearer or not, preferred or not.
 * Among progressive modes the rule is as before: the nearest. An
 * interlaced mode is taken when it is the only one within 0.5%. */
static const bs_display_os_mode interlaced_nearer[] = {{.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = true}, {.width = 1920, .height = 1080, .refresh_mhz = 49950, .preferred = false, .interlaced = false}};
static const bs_display_os_mode interlaced_preferred[] = {{.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = true, .interlaced = true},
                                                          {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = false}};
static const bs_display_os_mode interlaced_three[] = {
    {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = true}, {.width = 1920, .height = 1080, .refresh_mhz = 49950, .preferred = false, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = false}};
static const bs_display_os_mode interlaced_only[] = {{.width = 1920, .height = 1080, .refresh_mhz = 60000, .preferred = true, .interlaced = false}, {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = true}};
static const bs_display_os_mode interlaced_progressive_far[] = {{.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = true},
                                                                {.width = 1920, .height = 1080, .refresh_mhz = 49000, .preferred = false, .interlaced = false}};

#define MODES(a) a, sizeof a / sizeof a[0]

static const struct {
    const bs_display_os_mode *modes;
    size_t count;
    int32_t w, h, mhz;
    int want;
} picks[] = {
    {MODES(linuxbox), 3840, 2160, 23976, 7},
    {MODES(linuxbox), 3840, 2160, 23976024 / 1000, 7},
    {MODES(linuxbox), 3840, 2160, 24000, 6},
    {MODES(linuxbox), 3840, 2160, 25000, 5},
    {MODES(linuxbox), 3840, 2160, 29970, 4},
    {MODES(linuxbox), 3840, 2160, 50000, 2},
    {MODES(linuxbox), 3840, 2160, 59940, 1},
    {MODES(linuxbox), 3840, 2160, 60000, 0},
    {MODES(linuxbox), 1920, 1080, 23976, 9},
    {MODES(kyrel), 1920, 1080, 23976, 0},
    {MODES(kyrel), 1920, 1080, 24000, 1},
    {MODES(kyrel), 1920, 1080, 29970, 2},
    {MODES(kyrel), 1920, 1080, 30000, 3},
    {MODES(kyrel), 1920, 1080, 59940, 4},
    {MODES(kyrel), 1920, 1080, 60000, 5},
    {MODES(kyrel), 1280, 720, 60000, 6},
    {MODES(kyrel), 1920, 1080, 25000, -1},
    {MODES(kyrel), 1920, 1080, 50000, -1},
    {MODES(kyrel), 3840, 2160, 24000, -1},
    {MODES(kyrel), 1920, 1080, 59950, 4}, /* a CCD rate a little off still finds its mode */
    {MODES(kyrel), 1920, 1080, 23980, 0},
    {MODES(panel), 3840, 2160, 60000, 0},
    {MODES(panel), 3840, 2160, 23976, -1}, /* no film mode */
    {MODES(panel), 2560, 1440, 60000, -1}, /* no such size */
    {MODES(no_film), 3840, 2160, 23976, 1},
    {MODES(no_film), 3840, 2160, 25000, -1},
    {MODES(variable), 3840, 2160, 60000, -1},
    {MODES(tie_preferred_second), 3840, 2160, 23976, 1},
    {MODES(tie_none_preferred), 3840, 2160, 23976, 0},
    {MODES(interlaced_nearer), 1920, 1080, 50000, 1},
    {MODES(interlaced_preferred), 1920, 1080, 50000, 1},
    {MODES(interlaced_three), 1920, 1080, 50000, 2},
    {MODES(interlaced_only), 1920, 1080, 50000, 1},
    {MODES(interlaced_progressive_far), 1920, 1080, 50000, 0}, /* 2% off doesn't count */
};

static void test_the_one_pick_rule(void)
{
    for (size_t i = 0; i < sizeof picks / sizeof picks[0]; i++) {
        const bs_display_os_mode want = {.width = picks[i].w, .height = picks[i].h, .refresh_mhz = picks[i].mhz};
        int got = bs_display_modes_pick(picks[i].modes, picks[i].count, &want);
        if (got != picks[i].want)
            fprintf(stderr, "row %zu: %dx%d@%d picked %d, expected %d\n", i, (int)picks[i].w, (int)picks[i].h,
                    (int)picks[i].mhz, got, picks[i].want);
        CHECK_INT(got, picks[i].want);
    }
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
    RUN(test_the_one_pick_rule);
    RUN(test_mirror_and_virtual_devices_are_skipped);
    RUN(test_a_display_is_named_by_its_friendly_name);
    RUN(test_a_display_matches_its_name_or_device);
    RUN(test_a_switch_refused_behind_the_screensaver_says_so);
    RUN(test_a_blocked_reason_fits_the_answer);
    return test_report();
}
