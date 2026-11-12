#include "ui/accent.h"

#include <math.h>

/* The amber and its low shade as they were spelled before the accent was
 * configurable: the ratios between them define the low shade. */
static const bs_rgb AMBER = {1.0f, 0.74f, 0.36f};
static const bs_rgb AMBER_LOW = {0.95f, 0.66f, 0.30f};

static struct {
    bool ready;
    bs_rgb rgb;
    bs_color color, low, on;
} cur;

bs_color bs_accent_color_of(bs_rgb a) { return (bs_color){a.r, a.g, a.b, 1}; }

/* c * low / amber, in double: the product of two floats is exact in a
 * double, so the amber's channel gives the low constant back exactly. */
static float low_channel(float c, float low, float amber)
{
    double v = (double)c * (double)low / (double)amber;
    return (float)(v > 1 ? 1 : v);
}

bs_color bs_accent_low_of(bs_rgb a)
{
    return (bs_color){low_channel(a.r, AMBER_LOW.r, AMBER.r), low_channel(a.g, AMBER_LOW.g, AMBER.g),
                      low_channel(a.b, AMBER_LOW.b, AMBER.b), 1};
}

static double linear(float c)
{
    double v = c;
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

double bs_rgb_luminance(bs_rgb c) { return 0.2126 * linear(c.r) + 0.7152 * linear(c.g) + 0.0722 * linear(c.b); }

static double contrast(double l1, double l2)
{
    return l1 > l2 ? (l1 + 0.05) / (l2 + 0.05) : (l2 + 0.05) / (l1 + 0.05);
}

bs_color bs_accent_on_of(bs_rgb a)
{
    bs_color dark = BS_COLOR_BG, light = BS_COLOR_TEXT;
    double l = bs_rgb_luminance(a);
    double with_dark = contrast(l, bs_rgb_luminance((bs_rgb){dark.r, dark.g, dark.b}));
    double with_light = contrast(l, bs_rgb_luminance((bs_rgb){light.r, light.g, light.b}));
    return with_light > with_dark ? light : dark;
}

bs_color bs_rail_icon_color_of(bs_rgb a, bool notices, bool lit)
{
    return notices ? bs_accent_color_of(a) : lit ? BS_RAIL_ICON_LIT : BS_RAIL_ICON_DIM;
}

bs_color bs_rail_label_color_of(bool lit)
{
    return lit ? BS_RAIL_LABEL_LIT : BS_RAIL_LABEL_DIM;
}

void bs_accent_use(bs_rgb a)
{
    if (cur.ready && cur.rgb.r == a.r && cur.rgb.g == a.g && cur.rgb.b == a.b)
        return;
    cur.ready = true;
    cur.rgb = a;
    cur.color = bs_accent_color_of(a);
    cur.low = bs_accent_low_of(a);
    cur.on = bs_accent_on_of(a);
}

static void ensure(void)
{
    if (!cur.ready)
        bs_accent_use(BS_ACCENT_DEFAULT);
}

bs_color bs_accent(void)
{
    ensure();
    return cur.color;
}

bs_color bs_accent_tint(float alpha)
{
    ensure();
    bs_color c = cur.color;
    c.a = alpha;
    return c;
}

bs_color bs_accent_low(void)
{
    ensure();
    return cur.low;
}

bs_color bs_accent_on(void)
{
    ensure();
    return cur.on;
}
