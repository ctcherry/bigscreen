/* The painters' art boxes (src/ui/art_boxes.h) against the fit boxes art
 * is decoded for (texture_rules.h), UR-15: no painter draws art larger
 * than the size it was decoded for, so none is soft at 1080p. */
#include <stdio.h>

#include "../test.h"
#include "core/tunables.h"
#include "ui/art_boxes.h"
#include "ui/grid_layout.h"
#include "ui/texture_rules.h"

/* Every poster box fits the poster fit box. */
static void test_posters_fit(void)
{
    CHECK(BS_ART_BOX_HOME_POSTER_W <= BS_FIT_POSTER_W && BS_ART_BOX_HOME_POSTER_H <= BS_FIT_POSTER_H);
    bs_grid_layout g = bs_grid_layout_posters(BS_POSTER_GRID_COLUMNS); /* the Movies and Series grids */
    CHECK_AT(g.card_w <= BS_FIT_POSTER_W && g.card_h <= BS_FIT_POSTER_H, __FILE__, __LINE__,
             "the grids' %.1fx%.1f poster is larger than the %.0fx%.0f fit box", g.card_w, g.card_h,
             BS_FIT_POSTER_W, BS_FIT_POSTER_H);
}

/* Search's results are 250x375 since every page moved to the content
 * edges (Windows ticket 29), larger than the 224x336 fit box: decoded at
 * 240x360 from a 480x720 file at 1080p and drawn 4% larger. Changing it
 * (the fit box, so more memory for every poster, or the results' size) is
 * a decision for the Household's eyes, not this test (B8 report, UR-15);
 * until then this checks the gap is what it was, and fails once it closes
 * so whoever closes it moves the check into test_posters_fit. */
static void test_search_posters_known_gap(void)
{
    float w = BS_ART_BOX_SEARCH_POSTER_W, h = BS_ART_BOX_SEARCH_POSTER_H;
    int dw = 0, dh = 0;
    bs_fit_decoded_size(BS_FIT_CARD, 480, 720, 1920, 1080, true, &dw, &dh);
    fprintf(stderr, "  KNOWN (UR-15): Search's %.0fx%.0f posters against the %.0fx%.0f fit box (a 480x720 file "
            "decoded at %dx%d at 1080p)\n", w, h, BS_FIT_POSTER_W, BS_FIT_POSTER_H, dw, dh);
    CHECK_AT(w == 250 && h == 375, __FILE__, __LINE__, "Search's posters are %.1fx%.1f now: check them against the fit box",
             w, h);
    CHECK(w > BS_FIT_POSTER_W);
}

/* Home's landscape cards fit the landscape fit box. */
static void test_landscape_fits(void)
{
    CHECK(BS_ART_BOX_HOME_LANDSCAPE_W <= BS_FIT_LANDSCAPE_W && BS_ART_BOX_HOME_LANDSCAPE_H <= BS_FIT_LANDSCAPE_H);
}

/* Every logo box fits the logo fit box (a logo is fitted inside either). */
static void test_logos_fit(void)
{
    const struct {
        const char *where;
        float w, h;
    } box[] = {
        {"Home", BS_ART_BOX_HOME_LOGO_W, BS_ART_BOX_HOME_LOGO_H},
        {"Search", BS_ART_BOX_SEARCH_LOGO_W, BS_ART_BOX_SEARCH_LOGO_H},
        {"the Movie page", BS_ART_BOX_MOVIE_LOGO_W, BS_ART_BOX_MOVIE_LOGO_H},
        {"the Series page", BS_ART_BOX_SERIES_LOGO_W, BS_ART_BOX_SERIES_LOGO_H},
        {"the playback hold", BS_ART_BOX_HOLD_LOGO_W, BS_ART_BOX_HOLD_LOGO_H},
        {"a landscape card", BS_ART_BOX_HOME_LANDSCAPE_W * BS_ART_BOX_CARD_LOGO_W_SHARE,
         BS_ART_BOX_HOME_LANDSCAPE_H * BS_ART_BOX_CARD_LOGO_H_SHARE},
    };
    for (size_t i = 0; i < sizeof box / sizeof *box; i++)
        CHECK_AT(box[i].w <= BS_FIT_LOGO_W && box[i].h <= BS_FIT_LOGO_H, __FILE__, __LINE__,
                 "%s's %.0fx%.0f logo box is larger than the %.0fx%.0f fit box", box[i].where, box[i].w, box[i].h,
                 BS_FIT_LOGO_W, BS_FIT_LOGO_H);
}

int main(void)
{
    RUN(test_posters_fit);
    RUN(test_search_posters_known_gap);
    RUN(test_landscape_fits);
    RUN(test_logos_fit);
    return test_report();
}
