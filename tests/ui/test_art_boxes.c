/* The painters' art boxes (src/ui/art_boxes.h) against the fit boxes art
 * is decoded for (texture_rules.h), UR-15: each painter against its own
 * box (the grids and Home against the grid poster box, Search against
 * Search's), so none draws art larger than it was decoded for and none is
 * soft at 1080p. */
#include <stdio.h>

#include "../test.h"
#include "core/tunables.h"
#include "ui/art_boxes.h"
#include "ui/grid_layout.h"
#include "ui/texture_rules.h"

/* The grids' and Home's posters fit the grid poster fit box (BS_FIT_CARD);
 * a 480x720 file decodes at 240x360 at 1080p, as before UR-15. */
static void test_grid_and_home_posters_fit_their_box(void)
{
    CHECK_AT(BS_ART_BOX_HOME_POSTER_W <= BS_FIT_POSTER_W && BS_ART_BOX_HOME_POSTER_H <= BS_FIT_POSTER_H, __FILE__,
             __LINE__, "Home's %.0fx%.0f poster is larger than the %.0fx%.0f grid fit box", BS_ART_BOX_HOME_POSTER_W,
             BS_ART_BOX_HOME_POSTER_H, BS_FIT_POSTER_W, BS_FIT_POSTER_H);
    bs_grid_layout g = bs_grid_layout_posters(BS_POSTER_GRID_COLUMNS); /* the Movies and Series grids */
    CHECK_AT(g.card_w <= BS_FIT_POSTER_W && g.card_h <= BS_FIT_POSTER_H, __FILE__, __LINE__,
             "the grids' %.1fx%.1f poster is larger than the %.0fx%.0f grid fit box", g.card_w, g.card_h,
             BS_FIT_POSTER_W, BS_FIT_POSTER_H);
    int dw = 0, dh = 0;
    bs_fit_decoded_size(BS_FIT_CARD, 480, 720, 1920, 1080, true, &dw, &dh);
    CHECK_INT(dw, 240);
    CHECK_INT(dh, 360);
    CHECK(dw >= g.card_w && dh >= g.card_h); /* decoded at least as large as drawn */
}

/* Search's results (250x375 since Windows ticket 29) are larger than the
 * grids' posters, so they have their own fit box (BS_FIT_SEARCH_CARD): a
 * 480x720 file decodes at 300x450 at 1080p, at least as large as drawn,
 * while the grids keep 240x360 (UR-15). */
static void test_search_posters_fit_their_box(void)
{
    CHECK_AT(BS_ART_BOX_SEARCH_POSTER_W <= BS_FIT_SEARCH_POSTER_W && BS_ART_BOX_SEARCH_POSTER_H <= BS_FIT_SEARCH_POSTER_H,
             __FILE__, __LINE__, "Search's %.1fx%.1f posters are larger than the %.0fx%.0f Search fit box",
             BS_ART_BOX_SEARCH_POSTER_W, BS_ART_BOX_SEARCH_POSTER_H, BS_FIT_SEARCH_POSTER_W, BS_FIT_SEARCH_POSTER_H);
    int dw = 0, dh = 0;
    bs_fit_decoded_size(BS_FIT_SEARCH_CARD, 480, 720, 1920, 1080, true, &dw, &dh);
    CHECK_AT(dw >= BS_ART_BOX_SEARCH_POSTER_W && dh >= BS_ART_BOX_SEARCH_POSTER_H, __FILE__, __LINE__,
             "a 480x720 Search poster is decoded at %dx%d at 1080p, drawn at %.0fx%.0f", dw, dh,
             BS_ART_BOX_SEARCH_POSTER_W, BS_ART_BOX_SEARCH_POSTER_H);
    CHECK_INT(dw, 300);
    CHECK_INT(dh, 450);
    /* Search's box is the larger, which is why it is apart: were it not,
     * the grids' box would do for both. */
    CHECK(BS_FIT_SEARCH_POSTER_W > BS_FIT_POSTER_W);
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
    RUN(test_grid_and_home_posters_fit_their_box);
    RUN(test_search_posters_fit_their_box);
    RUN(test_landscape_fits);
    RUN(test_logos_fit);
    return test_report();
}
