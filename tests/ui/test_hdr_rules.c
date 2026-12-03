/* HDR output's rules (src/ui/hdr_rules.c): HDR10 or SDR per file, and the
 * surface's metadata from mpv's video-params. */
#include <math.h>

#include "../test.h"
#include "ui/hdr_rules.h"

static bs_hdr_inputs all_yes(void)
{
    return (bs_hdr_inputs){.allowed = true, .platform = true, .desktop_hdr = true, .transfer = "pq"};
}

static void test_pq_and_hlg_go_out_as_hdr10_when_everything_allows(void)
{
    bs_hdr_inputs in = all_yes();
    const char *why = NULL;
    CHECK_INT(bs_hdr_decide(&in, &why), BS_HDR_OUT_HDR10);
    CHECK_STR(why, "");
    in.transfer = "hlg";
    CHECK_INT(bs_hdr_decide(&in, NULL), BS_HDR_OUT_HDR10);
}

static void test_sdr_sources_stay_sdr(void)
{
    bs_hdr_inputs in = all_yes();
    const char *why = NULL;
    in.transfer = "bt.1886";
    CHECK_INT(bs_hdr_decide(&in, &why), BS_HDR_OUT_SDR);
    CHECK_STR(why, "not an HDR source");
    in.transfer = NULL;
    CHECK_INT(bs_hdr_decide(&in, &why), BS_HDR_OUT_SDR);
}

static void test_each_missing_condition_says_why(void)
{
    const char *why = NULL;
    bs_hdr_inputs in = all_yes();
    in.allowed = false;
    CHECK_INT(bs_hdr_decide(&in, &why), BS_HDR_OUT_SDR);
    CHECK_STR(why, "HDR off");
    in = all_yes();
    in.user_target = true;
    CHECK_INT(bs_hdr_decide(&in, &why), BS_HDR_OUT_SDR);
    CHECK_STR(why, "[mpv] sets the target");
    in = all_yes();
    in.platform = false;
    CHECK_INT(bs_hdr_decide(&in, &why), BS_HDR_OUT_SDR);
    CHECK_STR(why, "no HDR surface here");
    in = all_yes();
    in.desktop_hdr = false;
    CHECK_INT(bs_hdr_decide(&in, &why), BS_HDR_OUT_SDR);
    CHECK_STR(why, "desktop SDR");
}

static void test_the_files_mastering_data_is_passed_on(void)
{
    const double bt2020[8] = {0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290};
    bs_hdr_meta m;
    bs_hdr_meta_from_mpv(bt2020, 0.0001, 4000, 1500, 400, &m);
    CHECK_INT(m.red_x, 708000);
    CHECK_INT(m.green_y, 797000);
    CHECK_INT(m.white_x, 312700);
    CHECK_INT(m.min_lum, 1);
    CHECK_INT(m.max_lum, 4000);
    CHECK(!m.lum_assumed);
    CHECK_INT(m.max_cll, 1500);
    CHECK_INT(m.max_fall, 400);
}

static void test_missing_mastering_data_is_p3_at_1000_nits(void)
{
    bs_hdr_meta m;
    bs_hdr_meta_from_mpv(NULL, NAN, NAN, NAN, NAN, &m);
    CHECK_INT(m.red_x, 680000);
    CHECK_INT(m.blue_y, 60000);
    CHECK_INT(m.max_lum, 1000);
    CHECK(m.lum_assumed);
    CHECK_INT(m.min_lum, 50);
    CHECK_INT(m.max_cll, 0);
    CHECK_INT(m.max_fall, 0);
    const double zeros[8] = {0};
    bs_hdr_meta_from_mpv(zeros, 0, 0, 0, 0, &m);
    CHECK_INT(m.red_x, 680000);
    CHECK_INT(m.max_lum, 1000);
}

static void test_nonsense_values_are_left_out(void)
{
    bs_hdr_meta m;
    /* A peak below 100 cd/m² is no mastering display; a FALL above the CLL
     * breaks the protocol's rule. */
    bs_hdr_meta_from_mpv(NULL, 0.01, 50, 800, 900, &m);
    CHECK_INT(m.max_lum, 1000);
    CHECK_INT(m.min_lum, 50);
    CHECK_INT(m.max_cll, 800);
    CHECK_INT(m.max_fall, 0);
}

int main(void)
{
    RUN(test_pq_and_hlg_go_out_as_hdr10_when_everything_allows);
    RUN(test_sdr_sources_stay_sdr);
    RUN(test_each_missing_condition_says_why);
    RUN(test_the_files_mastering_data_is_passed_on);
    RUN(test_missing_mastering_data_is_p3_at_1000_nits);
    RUN(test_nonsense_values_are_left_out);
    return test_report();
}
