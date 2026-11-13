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

/* Search's results (250x375 since Windows ticket 29) were larger than
 * the old 224x336 fit box, so drawn 4% larger than decoded at 1080p; the
 * fit box now follows the largest poster box (UR-15). */
static void test_search_posters_fit(void)
{
    CHECK_AT(BS_ART_BOX_SEARCH_POSTER_W <= BS_FIT_POSTER_W && BS_ART_BOX_SEARCH_POSTER_H <= BS_FIT_POSTER_H, __FILE__,
             __LINE__, "Search's %.1fx%.1f posters are larger than the %.0fx%.0f fit box",
             BS_ART_BOX_SEARCH_POSTER_W, BS_ART_BOX_SEARCH_POSTER_H, BS_FIT_POSTER_W, BS_FIT_POSTER_H);
    /* What that means at 1080p for a 480x720 file: decoded at least as
     * large as drawn. */
    int dw = 0, dh = 0;
    bs_fit_decoded_size(BS_FIT_CARD, 480, 720, 1920, 1080, true, &dw, &dh);
    CHECK_AT(dw >= BS_ART_BOX_SEARCH_POSTER_W && dh >= BS_ART_BOX_SEARCH_POSTER_H, __FILE__, __LINE__,
             "a 480x720 poster is decoded at %dx%d at 1080p, drawn at %.0fx%.0f", dw, dh,
             BS_ART_BOX_SEARCH_POSTER_W, BS_ART_BOX_SEARCH_POSTER_H);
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
    RUN(test_search_posters_fit);
    RUN(test_landscape_fits);
    RUN(test_logos_fit);
    return test_report();
}
