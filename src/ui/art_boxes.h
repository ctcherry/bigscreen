/*
 * The boxes the painters draw art in, on the 1920x1080 canvas: the cards'
 * posters and landscape art, and the clearlogos' boxes (a logo is fitted
 * inside, keeping its aspect). Art is decoded for the fit boxes in
 * texture_rules.h (BS_FIT_POSTER_W and so on); a painter drawing art
 * larger than its fit box gets art decoded smaller than drawn, soft at
 * 1080p, with nothing else to show it. tests/ui/test_art_boxes.c ties
 * each box here to its fit box (UR-15): a painter that changes the size it
 * draws art at changes it here.
 *
 * The Movies and Series grids' posters come from bs_grid_layout_posters
 * (grid_layout.c) at BS_POSTER_GRID_COLUMNS; the test checks those too.
 */
#ifndef BS_UI_ART_BOXES_H
#define BS_UI_ART_BOXES_H

#include "ui/grid_layout.h"

/* Home's rows (home.c): poster and landscape cards. */
#define BS_ART_BOX_HOME_POSTER_W 200.0f
#define BS_ART_BOX_HOME_POSTER_H 300.0f
#define BS_ART_BOX_HOME_LANDSCAPE_W 420.0f
#define BS_ART_BOX_HOME_LANDSCAPE_H 236.0f

/* Search's results (search.c): four poster columns from the keyboard's
 * right to the content's right edge. */
#define BS_ART_BOX_SEARCH_KEY_SIZE 76.0f
#define BS_ART_BOX_SEARCH_KEY_GAP 10.0f
#define BS_ART_BOX_SEARCH_KEY_COLUMNS 6
#define BS_ART_BOX_SEARCH_KEYS_W \
    (BS_ART_BOX_SEARCH_KEY_COLUMNS * BS_ART_BOX_SEARCH_KEY_SIZE + \
     (BS_ART_BOX_SEARCH_KEY_COLUMNS - 1) * BS_ART_BOX_SEARCH_KEY_GAP)
#define BS_ART_BOX_SEARCH_RESULTS_GAP 82.0f /* the keyboard to the results */
#define BS_ART_BOX_SEARCH_RESULTS_LEFT (BS_CONTENT_LEFT + BS_ART_BOX_SEARCH_KEYS_W + BS_ART_BOX_SEARCH_RESULTS_GAP)
#define BS_ART_BOX_SEARCH_RESULTS_W (BS_CONTENT_RIGHT - BS_ART_BOX_SEARCH_RESULTS_LEFT)
#define BS_ART_BOX_SEARCH_RESULT_COLUMNS 4
#define BS_ART_BOX_SEARCH_RESULT_GAP_X 24.0f
#define BS_ART_BOX_SEARCH_POSTER_W                                                                     \
    ((BS_ART_BOX_SEARCH_RESULTS_W - (BS_ART_BOX_SEARCH_RESULT_COLUMNS - 1) * BS_ART_BOX_SEARCH_RESULT_GAP_X) / \
     BS_ART_BOX_SEARCH_RESULT_COLUMNS)
#define BS_ART_BOX_SEARCH_POSTER_H (BS_ART_BOX_SEARCH_POSTER_W * 1.5f)

/* A landscape card's clearlogo (cards.c), as shares of the card. */
#define BS_ART_BOX_CARD_LOGO_W_SHARE 0.58f
#define BS_ART_BOX_CARD_LOGO_H_SHARE 0.36f

/* The information areas' and the playback hold's clearlogo boxes. */
#define BS_ART_BOX_HOME_LOGO_W 620.0f /* home.c */
#define BS_ART_BOX_HOME_LOGO_H 118.0f
#define BS_ART_BOX_SEARCH_LOGO_W 560.0f /* search.c */
#define BS_ART_BOX_SEARCH_LOGO_H 110.0f
#define BS_ART_BOX_MOVIE_LOGO_W 760.0f /* movie_page.c */
#define BS_ART_BOX_MOVIE_LOGO_H 220.0f
#define BS_ART_BOX_SERIES_LOGO_W 720.0f /* series_page.c */
#define BS_ART_BOX_SERIES_LOGO_H 150.0f
#define BS_ART_BOX_HOLD_LOGO_W 720.0f /* playback_hold.c */
#define BS_ART_BOX_HOLD_LOGO_H 280.0f

#endif
