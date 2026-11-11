/*
 * Where the information area's lines fall (ticket 38): the pure numbers
 * info_area.c draws with, so a page can place what sits below the overview
 * (Search's results) clear of it, and tests/ui/ can check that. At scale 1;
 * multiply by bs_info_layout.scale.
 */
#ifndef BS_UI_INFO_EXTENT_H
#define BS_UI_INFO_EXTENT_H

#define BS_INFO_DETAILS_GAP 64.0f  /* logo bottom to the details baseline */
#define BS_INFO_OVERVIEW_SIZE 36.0f
#define BS_INFO_OVERVIEW_LINE 52.0f
#define BS_INFO_OVERVIEW_GAP 74.0f /* details baseline to the first overview baseline */
#define BS_INFO_DESCENT 0.25f      /* of the type size: the deepest glyphs below the baseline */

/* The lowest ink of an overview of `lines` lines (details line present) on
 * a logo_bottom line, at scale 1: the last baseline plus its descent. */
#define BS_INFO_OVERVIEW_BOTTOM(logo_bottom, lines)                                                       \
    ((logo_bottom) + BS_INFO_DETAILS_GAP + BS_INFO_OVERVIEW_GAP + BS_INFO_OVERVIEW_LINE * ((lines) - 1) + \
     BS_INFO_OVERVIEW_SIZE * BS_INFO_DESCENT)

#endif
