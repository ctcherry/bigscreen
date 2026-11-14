/* The texture cache's pure rules (src/ui/texture_rules.c): the size art is
 * decoded at for the framebuffer, which art gets mip levels, and the
 * pruning and byte caps. */
#include "../test.h"
#include "ui/texture_rules.h"

static void fit(bs_fit_kind kind, int w, int h, int fb_w, int fb_h, int *scale)
{
    int min_w, min_h;
    bs_fit_min_size(kind, w, h, fb_w, fb_h, &min_w, &min_h);
    *scale = bs_fit_jpeg_scale(w, h, min_w, min_h);
}

static void test_a_poster_at_1080p_decodes_at_half(void)
{
    int min_w, min_h, m;
    bs_fit_min_size(BS_FIT_CARD, 480, 720, 1920, 1080, &min_w, &min_h);
    /* The grids' and Home's poster box (224x336) and a margin, no more. */
    CHECK(min_w >= 224 && min_h >= 336);
    CHECK(min_w <= 240 && min_h <= 360);
    fit(BS_FIT_CARD, 480, 720, 1920, 1080, &m);
    CHECK_INT(m, 4); /* 240x360 */
}

/* Search's results are drawn 250x375, larger than the grids' posters: its
 * own kind decodes them at five eighths, so only they pay for it (UR-15). */
static void test_a_search_poster_at_1080p_decodes_at_five_eighths(void)
{
    int min_w, min_h, m;
    bs_fit_min_size(BS_FIT_SEARCH_CARD, 480, 720, 1920, 1080, &min_w, &min_h);
    CHECK(min_w >= 250 && min_h >= 375);
    CHECK(min_w <= 263 && min_h <= 394);
    fit(BS_FIT_SEARCH_CARD, 480, 720, 1920, 1080, &m);
    CHECK_INT(m, 5); /* 300x450 */
    /* A landscape card file is a landscape card in either kind. */
    int m_card;
    fit(BS_FIT_SEARCH_CARD, 800, 450, 1920, 1080, &m);
    fit(BS_FIT_CARD, 800, 450, 1920, 1080, &m_card);
    CHECK_INT(m, m_card);
    /* At 4K both are full size; in a small window both shrink. */
    fit(BS_FIT_SEARCH_CARD, 480, 720, 3840, 2160, &m);
    CHECK_INT(m, 8);
    fit(BS_FIT_SEARCH_CARD, 480, 720, 960, 540, &m);
    CHECK_INT(m, 3); /* 180x270 covers 125x188 and the margin */
    CHECK(bs_fit_needs_mips(BS_FIT_SEARCH_CARD, 480));
}

static void test_a_landscape_card_at_1080p_decodes_at_five_eighths(void)
{
    int m;
    fit(BS_FIT_CARD, 800, 450, 1920, 1080, &m);
    CHECK_INT(m, 5); /* 500x281 covers 420x236 and the margin */
}

static void test_4k_keeps_the_full_size(void)
{
    int m;
    fit(BS_FIT_CARD, 480, 720, 3840, 2160, &m);
    CHECK_INT(m, 8);
    fit(BS_FIT_CARD, 800, 450, 3840, 2160, &m);
    CHECK_INT(m, 8);
    fit(BS_FIT_BACKDROP, 1920, 1080, 3840, 2160, &m);
    CHECK_INT(m, 8);
    /* The dev box's 3840x2015 window: still full size. */
    fit(BS_FIT_CARD, 480, 720, 3840, 2015, &m);
    CHECK_INT(m, 8);
}

static void test_backdrops_and_logos_stay_full_at_1080p(void)
{
    int m;
    fit(BS_FIT_BACKDROP, 1920, 1080, 1920, 1080, &m);
    CHECK_INT(m, 8);
    fit(BS_FIT_BACKDROP, 960, 540, 1920, 1080, &m); /* the fallback: drawn full screen too */
    CHECK_INT(m, 8);
    int min_w, min_h;
    bs_fit_min_size(BS_FIT_LOGO, 800, 310, 1920, 1080, &min_w, &min_h);
    CHECK(min_w >= 720); /* the playback hold's 720x280 box */
}

static void test_a_small_window_decodes_smaller_still(void)
{
    int m;
    fit(BS_FIT_CARD, 480, 720, 960, 540, &m);
    CHECK_INT(m, 2); /* 120x180 covers 112x168 and the margin */
    fit(BS_FIT_BACKDROP, 1920, 1080, 1280, 720, &m);
    CHECK_INT(m, 6);
    /* Letterboxed: the cards follow the fitted canvas, the backdrop the window. */
    fit(BS_FIT_CARD, 480, 720, 3840, 1080, &m);
    CHECK_INT(m, 4); /* as at 1080p */
    fit(BS_FIT_BACKDROP, 1920, 1080, 3840, 1080, &m);
    CHECK_INT(m, 8);
}

static void test_a_degenerate_framebuffer_or_image_is_full_size(void)
{
    int min_w, min_h;
    bs_fit_min_size(BS_FIT_CARD, 480, 720, 0, 0, &min_w, &min_h);
    CHECK_INT(min_w, 480);
    CHECK_INT(min_h, 720);
    bs_fit_min_size(BS_FIT_CARD, 0, 720, 1920, 1080, &min_w, &min_h);
    CHECK_INT(min_w, 0);
    CHECK_INT(bs_fit_jpeg_scale(480, 720, 480, 720), 8);
    CHECK_INT(bs_fit_jpeg_scale(480, 720, 1, 1), 1);
}

static void test_only_full_size_backdrops_go_without_mips(void)
{
    CHECK(!bs_fit_needs_mips(BS_FIT_BACKDROP, 1920));
    CHECK(!bs_fit_needs_mips(BS_FIT_BACKDROP, 1280));
    CHECK(bs_fit_needs_mips(BS_FIT_BACKDROP, 960)); /* the fallback is a landscape card's art too */
    CHECK(bs_fit_needs_mips(BS_FIT_CARD, 480));
    CHECK(bs_fit_needs_mips(BS_FIT_CARD, 800));
    CHECK(bs_fit_needs_mips(BS_FIT_LOGO, 800));
}

static void test_texture_bytes(void)
{
    CHECK(bs_fit_texture_bytes(1920, 1080, false) == (size_t)1920 * 1080 * 4);
    /* A chain is about a third more. */
    size_t with = bs_fit_texture_bytes(480, 720, true), without = bs_fit_texture_bytes(480, 720, false);
    CHECK(with > without * 13 / 10 && with <= without * 4 / 3);
    CHECK(bs_fit_texture_bytes(1, 1, true) == 4);
    CHECK(bs_fit_texture_bytes(2, 1, true) == 12);
}

static void test_decoded_art_goes_stale_after_keep_frames(void)
{
    CHECK(!bs_fit_stale(100, 100, 10));
    CHECK(!bs_fit_stale(110, 100, 10));
    CHECK(bs_fit_stale(111, 100, 10));
    CHECK(!bs_fit_stale(5, 0, 10)); /* early frames */
}

static void test_over_cap_drops_the_first_until_under(void)
{
    size_t bytes[] = {10, 20, 30, 40};
    CHECK(bs_fit_over_cap(100, 100, bytes, 4) == 0);
    CHECK(bs_fit_over_cap(101, 100, bytes, 4) == 1);
    CHECK(bs_fit_over_cap(111, 100, bytes, 4) == 2);
    CHECK(bs_fit_over_cap(200, 100, bytes, 4) == 4);
    CHECK(bs_fit_over_cap(1000, 100, bytes, 4) == 4); /* can't get under: drops all it has */
    CHECK(bs_fit_over_cap(50, 100, NULL, 0) == 0);
}

static void test_new_storage_first_step_or_when_it_fits(void)
{
    /* First step: under a quarter of the budget spent, whatever its cost. */
    CHECK(bs_fit_may_make_storage(true, 0.0, 1.0, 5.0));
    CHECK(bs_fit_may_make_storage(true, 0.24, 1.0, 0.1));
    CHECK(!bs_fit_may_make_storage(true, 0.25, 1.0, 0.1));
    /* Later: only if its estimate fits what is left. */
    CHECK(bs_fit_may_make_storage(false, 0.8, 1.0, 0.08));  /* a poster's after a poster's chunks */
    CHECK(!bs_fit_may_make_storage(false, 0.8, 1.0, 0.2));
    CHECK(!bs_fit_may_make_storage(false, 0.5, 1.0, 0.5));  /* exactly the budget: no */
    CHECK(!bs_fit_may_make_storage(false, 0.1, 1.0, 3.0));  /* a backdrop's: never on top of chunks */
    CHECK(!bs_fit_may_make_storage(false, 1.2, 1.0, 0.0));  /* over already */
}

static void test_median_ignores_the_odd_slow_one(void)
{
    CHECK(bs_fit_median(NULL, 0) == 0);
    double one[] = {0.3};
    CHECK(bs_fit_median(one, 1) == 0.3);
    double odd[] = {0.08, 3.1, 0.07, 0.09, 0.06};
    CHECK(bs_fit_median(odd, 5) == 0.08);
    CHECK(odd[1] == 3.1 && odd[4] == 0.06); /* unchanged */
    double even[] = {4.0, 1.0, 3.0, 2.0};
    CHECK(bs_fit_median(even, 4) == 2.5);
}

static void test_caps_grow_with_the_framebuffer_up_to_a_limit(void)
{
    size_t mb = 1u << 20;
    CHECK(bs_fit_scale_cap(192 * mb, 1920, 1080, 2) == 192 * mb);
    CHECK(bs_fit_scale_cap(192 * mb, 1280, 720, 2) == 192 * mb); /* never below the 1080p cap */
    CHECK(bs_fit_scale_cap(192 * mb, 3840, 2160, 2) == 384 * mb);
    CHECK(bs_fit_scale_cap(48 * mb, 3840, 2160, 4) == 192 * mb);
    CHECK(bs_fit_scale_cap(48 * mb, 2560, 1440, 4) > 85 * mb); /* 1.78x */
    CHECK(bs_fit_scale_cap(48 * mb, 2560, 1440, 4) < 86 * mb);
    CHECK(bs_fit_scale_cap(48 * mb, 0, 0, 4) == 48 * mb);
}

/* What art_codec.c decodes a w x h JPEG of this kind at: the scale its
 * loop picks, each side rounded up as libjpeg's output_width is. */
static void decoded(bs_fit_kind kind, int w, int h, int fb_w, int fb_h, int *out_w, int *out_h)
{
    int min_w, min_h;
    bs_fit_min_size(kind, w, h, fb_w, fb_h, &min_w, &min_h);
    int m = 8;
    for (int s = 1; s <= 8; s++)
        if ((long long)w * s / 8 >= min_w && (long long)h * s / 8 >= min_h) {
            m = s;
            break;
        }
    *out_w = (w * m + 7) / 8;
    *out_h = (h * m + 7) / 8;
}

/* Ticket 57: the pool's pre-made entry for the first cards is the size
 * their art decodes at (the pool takes only an exact size and levels). */
static void test_the_first_cards_storage_is_the_size_their_art_decodes_at(void)
{
    int w, h;
    bs_fit_decoded_size(BS_FIT_CARD, 480, 720, 1920, 1080, true, &w, &h);
    CHECK_INT(w, 240); /* winbox's "240x360 with mips" */
    CHECK_INT(h, 360);
    bs_fit_decoded_size(BS_FIT_CARD, 800, 450, 1920, 1080, true, &w, &h);
    CHECK_INT(w, 500);
    CHECK_INT(h, 282); /* 281.25 rounded up, as libjpeg does */
    bs_fit_decoded_size(BS_FIT_CARD, 480, 720, 3840, 2160, true, &w, &h);
    CHECK_INT(w, 480);
    CHECK_INT(h, 720);
    bs_fit_decoded_size(BS_FIT_CARD, 800, 450, 3840, 2160, true, &w, &h);
    CHECK_INT(w, 800);
    CHECK_INT(h, 450);
    /* Unfitted (BIGSCREEN_ART_FIT=0): the file's size. */
    bs_fit_decoded_size(BS_FIT_CARD, 800, 450, 1920, 1080, false, &w, &h);
    CHECK_INT(w, 800);
    CHECK_INT(h, 450);
    /* Every framebuffer: the same as the decoder's own choice. */
    static const int fbs[][2] = {{1920, 1080}, {3840, 2160}, {3840, 2015}, {2560, 1440}, {1280, 720},
                                 {1366, 768},  {960, 540},   {1920, 1200}, {800, 600},   {7680, 4320}};
    static const int files[][2] = {{480, 720}, {800, 450}};
    for (size_t i = 0; i < sizeof fbs / sizeof *fbs; i++)
        for (size_t f = 0; f < 2; f++) {
            int dw, dh;
            decoded(BS_FIT_CARD, files[f][0], files[f][1], fbs[i][0], fbs[i][1], &dw, &dh);
            bs_fit_decoded_size(BS_FIT_CARD, files[f][0], files[f][1], fbs[i][0], fbs[i][1], true, &w, &h);
            CHECK_INT(w, dw);
            CHECK_INT(h, dh);
        }
}

/* UL-9, UR-4: a pump that can do nothing stops the 8 ms pumping until a
 * frame or a loader's result. */
static void test_a_pump_that_did_nothing_with_no_fence_out_is_blocked(void)
{
    CHECK(bs_fit_pump_blocked(false, 0));
}

static void test_a_fence_still_out_is_not_a_block(void)
{
    CHECK(!bs_fit_pump_blocked(false, 1));
    CHECK(!bs_fit_pump_blocked(false, 3));
}

static void test_progress_is_never_a_block(void)
{
    CHECK(!bs_fit_pump_blocked(true, 0));
    CHECK(!bs_fit_pump_blocked(true, 2));
}

int main(void)
{
    RUN(test_a_poster_at_1080p_decodes_at_half);
    RUN(test_a_search_poster_at_1080p_decodes_at_five_eighths);
    RUN(test_a_landscape_card_at_1080p_decodes_at_five_eighths);
    RUN(test_4k_keeps_the_full_size);
    RUN(test_backdrops_and_logos_stay_full_at_1080p);
    RUN(test_a_small_window_decodes_smaller_still);
    RUN(test_a_degenerate_framebuffer_or_image_is_full_size);
    RUN(test_only_full_size_backdrops_go_without_mips);
    RUN(test_texture_bytes);
    RUN(test_decoded_art_goes_stale_after_keep_frames);
    RUN(test_over_cap_drops_the_first_until_under);
    RUN(test_new_storage_first_step_or_when_it_fits);
    RUN(test_median_ignores_the_odd_slow_one);
    RUN(test_caps_grow_with_the_framebuffer_up_to_a_limit);
    RUN(test_the_first_cards_storage_is_the_size_their_art_decodes_at);
    RUN(test_a_pump_that_did_nothing_with_no_fence_out_is_blocked);
    RUN(test_a_fence_still_out_is_not_a_block);
    RUN(test_progress_is_never_a_block);
    return test_report();
}
