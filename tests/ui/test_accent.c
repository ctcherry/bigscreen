/* The accent colour's shades and the label colour on it (src/ui/accent.c,
 * Windows ticket 33). The default must give back, bit for bit, the
 * constants the UI drew with before the accent was configurable. */
#include <math.h>

#include "../test.h"
#include "ui/accent.h"

/* The colours as they were spelled before ticket 33. */
#define OLD_AMBER ((bs_color){1.0f, 0.74f, 0.36f, 1})
#define OLD_AMBER_LOW ((bs_color){0.95f, 0.66f, 0.30f, 1})
#define OLD_HEADER_TINT ((bs_color){1.0f, 0.74f, 0.36f, 0.22f})

static bool same(bs_color a, bs_color b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }
static bool near(bs_color a, bs_color b)
{
    return fabsf(a.r - b.r) < 1e-6f && fabsf(a.g - b.g) < 1e-6f && fabsf(a.b - b.b) < 1e-6f && a.a == b.a;
}

static const bs_rgb TEAL = {0x3C / 255.0f, 0xC8 / 255.0f, 0xC8 / 255.0f};
static const bs_rgb BLUE = {0x40 / 255.0f, 0x60 / 255.0f, 0xE0 / 255.0f};

static void test_the_default_gives_the_old_constants_exactly(void)
{
    CHECK(same(bs_accent_color_of(BS_ACCENT_DEFAULT), OLD_AMBER));
    CHECK(same(bs_accent_low_of(BS_ACCENT_DEFAULT), OLD_AMBER_LOW));
    CHECK(same(bs_accent_on_of(BS_ACCENT_DEFAULT), BS_COLOR_BG));
}

static void test_the_current_accent_is_the_default_until_set(void)
{
    /* Before the renderer's first frame (and in the keys window). */
    CHECK(same(bs_accent(), OLD_AMBER));
    CHECK(same(bs_accent_low(), OLD_AMBER_LOW));
    CHECK(same(bs_accent_tint(0.22f), OLD_HEADER_TINT));
    CHECK(same(bs_accent_on(), BS_COLOR_BG));

    bs_accent_use(TEAL);
    CHECK(same(bs_accent(), (bs_color){TEAL.r, TEAL.g, TEAL.b, 1}));
    CHECK(same(bs_accent_low(), bs_accent_low_of(TEAL)));
    CHECK(bs_accent_tint(0.22f).a == 0.22f && bs_accent_tint(0.22f).g == TEAL.g);

    bs_accent_use(BS_ACCENT_DEFAULT);
    CHECK(same(bs_accent(), OLD_AMBER));
    CHECK(same(bs_accent_low(), OLD_AMBER_LOW));
    CHECK(same(bs_accent_tint(0.22f), OLD_HEADER_TINT));
    CHECK(same(bs_accent_on(), BS_COLOR_BG));
}

static void test_the_default_spelled_in_bytes_is_the_default(void)
{
    /* #FFBD5C is what the docs give as the default: writing it out changes nothing. */
    bs_rgb c = bs_rgb_from_bytes(255, 189, 92);
    CHECK(c.r == 1.0f && c.g == 0.74f && c.b == 0.36f);
    c = bs_rgb_from_bytes(0x3C, 0xC8, 0xC8);
    CHECK(c.r == TEAL.r && c.g == TEAL.g && c.b == TEAL.b);
    c = bs_rgb_from_bytes(255, 189, 93); /* one off: the plain bytes */
    CHECK(c.r == 1.0f && c.g == 189 / 255.0f && c.b == 93 / 255.0f);
}

static void test_the_low_shade_keeps_the_ambers_ratios(void)
{
    bs_color low = bs_accent_low_of((bs_rgb){1, 1, 1});
    CHECK(near(low, (bs_color){0.95f, 0.66f / 0.74f, 0.30f / 0.36f, 1}));
    CHECK(same(bs_accent_low_of((bs_rgb){0, 0, 0}), (bs_color){0, 0, 0, 1}));
    bs_color blue = bs_accent_low_of(BLUE);
    CHECK(near(blue, (bs_color){BLUE.r * 0.95f, BLUE.g * 0.66f / 0.74f, BLUE.b * 0.30f / 0.36f, 1}));
    CHECK(blue.r <= BLUE.r && blue.g <= BLUE.g && blue.b <= BLUE.b); /* never brighter */
}

static void test_luminance_runs_from_black_to_white(void)
{
    CHECK(bs_rgb_luminance((bs_rgb){0, 0, 0}) == 0);
    CHECK(fabs(bs_rgb_luminance((bs_rgb){1, 1, 1}) - 1) < 1e-9);
    CHECK(fabs(bs_rgb_luminance((bs_rgb){1, 0, 0}) - 0.2126) < 1e-9);
    CHECK(bs_rgb_luminance(BLUE) < bs_rgb_luminance(TEAL));
}

static void test_labels_on_the_accent_are_dark_or_light_by_its_luminance(void)
{
    /* Bright accents keep the dark label (the amber's own); dark ones get the light text. */
    CHECK(same(bs_accent_on_of(BS_ACCENT_DEFAULT), BS_COLOR_BG));
    CHECK(same(bs_accent_on_of(TEAL), BS_COLOR_BG));
    CHECK(same(bs_accent_on_of((bs_rgb){1, 1, 1}), BS_COLOR_BG));
    CHECK(same(bs_accent_on_of((bs_rgb){1, 0, 0}), BS_COLOR_BG));
    CHECK(same(bs_accent_on_of(BLUE), BS_COLOR_TEXT));
    CHECK(same(bs_accent_on_of((bs_rgb){0x20 / 255.0f, 0x30 / 255.0f, 0x80 / 255.0f}), BS_COLOR_TEXT));
    CHECK(same(bs_accent_on_of((bs_rgb){0, 0, 0}), BS_COLOR_TEXT));
    CHECK(same(bs_accent_on_of((bs_rgb){0.5f, 0, 0.5f}), BS_COLOR_TEXT));
}

static void test_the_rails_icons_are_neutral_white_whatever_the_accent(void)
{
    /* Ticket 59: the current icon is white with no warm cast, never the
     * accent; the bar and ring carry the accent. Only the Notices dot is it. */
    static const bs_rgb accents[] = {BS_ACCENT_DEFAULT, {1, 0x5F / 255.0f, 0}, {0x3C / 255.0f, 0xC8 / 255.0f, 0xC8 / 255.0f}};
    for (size_t i = 0; i < sizeof accents / sizeof accents[0]; i++) {
        bs_color lit = bs_rail_icon_color_of(accents[i], false, true);
        bs_color dim = bs_rail_icon_color_of(accents[i], false, false);
        CHECK(same(lit, (bs_color){1, 1, 1, 1}));
        CHECK(dim.r == dim.g && dim.g == dim.b && dim.r == 1); /* neutral, not the warm off-white */
        CHECK(dim.a > 0.3f && dim.a < 1);
        CHECK(same(bs_rail_icon_color_of(accents[i], true, false), bs_accent_color_of(accents[i])));
        CHECK(same(bs_rail_icon_color_of(accents[i], true, true), bs_accent_color_of(accents[i])));
    }
}

static void test_the_rails_labels_are_neutral_white_whatever_the_accent(void)
{
    /* Ticket 59b: the labels are white like the icons; no accent, no warm cast. */
    bs_color lit = bs_rail_label_color_of(true);
    bs_color dim = bs_rail_label_color_of(false);
    CHECK(same(lit, (bs_color){1, 1, 1, 1}));
    CHECK(dim.r == 1 && dim.g == 1 && dim.b == 1);
    CHECK(dim.a > 0.5f && dim.a < 1);
    /* Never the accent, whichever one is set. */
    static const bs_rgb accents[] = {BS_ACCENT_DEFAULT, {1, 0x5F / 255.0f, 0}};
    for (size_t i = 0; i < sizeof accents / sizeof accents[0]; i++) {
        bs_color a = bs_accent_color_of(accents[i]);
        CHECK(!same(lit, a) && !same(dim, a));
    }
}

int main(void)
{
    RUN(test_the_default_gives_the_old_constants_exactly);
    RUN(test_the_current_accent_is_the_default_until_set);
    RUN(test_the_default_spelled_in_bytes_is_the_default);
    RUN(test_the_low_shade_keeps_the_ambers_ratios);
    RUN(test_luminance_runs_from_black_to_white);
    RUN(test_labels_on_the_accent_are_dark_or_light_by_its_luminance);
    RUN(test_the_rails_icons_are_neutral_white_whatever_the_accent);
    RUN(test_the_rails_labels_are_neutral_white_whatever_the_accent);
    return test_report();
}
