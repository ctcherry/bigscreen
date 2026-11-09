/* What other screens and the Menu need from the Series page. */
#ifndef BS_SCREENS_SERIES_PAGE_H
#define BS_SCREENS_SERIES_PAGE_H

#include <stdbool.h>

#include "core/screens/screen.h"

/* Params for pushing BS_SCREEN_series_page (copied). */
typedef struct bs_series_page_params {
    const char *series_key;  /* "tvdb:<id>" */
    /* Open with this Episode's row focused (Go to Series, and Home's
     * Recently Added Episodes in ticket 15); NULL = the usual start, on the
     * main button. */
    const char *episode_key;
} bs_series_page_params;

/* Whether `screen` is the Series page for `series_key`. */
bool bs_series_page_is_for(const bs_screen *screen, const char *series_key);

#endif
