/*
 * Code-only tunables: the hard-coded values the spec names, in one place.
 * Config-file values and their defaults live in config.c instead.
 * Add new constants here, grouped by the module that owns them.
 */
#ifndef BS_TUNABLES_H
#define BS_TUNABLES_H

/* Library Rules */
#define BS_RESUME_MIN_MS (2 * 60 * 1000)          /* Resume Point needs 2 min ... */
#define BS_RESUME_MIN_FRACTION 0.05               /* ... or 5%, whichever is smaller */
#define BS_NEXT_UP_WINDOW_DAYS 183                /* watched in the last 6 months */
#define BS_RECENTLY_ADDED_WINDOW_DAYS 30
#define BS_HOME_ROW_CAP 20

/* Playback Controller */
#define BS_RESUME_REWIND_MS 5000
#define BS_OVERLAY_HIDE_MS 4000
#define BS_SEEK_STEP_MS 10000
#define BS_BURN_IN_DIM_MS (5 * 60 * 1000)
#define BS_BURN_IN_STOP_MS (30 * 60 * 1000)
#define BS_SHARE_STALL_SPINNER_MS 5000
#define BS_SHARE_STALL_STOP_MS 60000

/* Display Mode Switcher (the re-lock delays are config) */
#define BS_DISPLAY_RATE_STRICT 0.0005    /* 0.05%: tells 23.976 from 24 and 59.94 from 60 */
#define BS_DISPLAY_RATE_LOOSE 0.005      /* 0.5%: an estimated frame rate */
#define BS_DISPLAY_RATE_MAX_MULTIPLE 5   /* a display rate up to 5x the frame rate matches */
#define BS_DISPLAY_ANSWER_TIMEOUT_MS 10000 /* no applied()/failed() by then: play at the current rate */

/* Input Mapper */
#define BS_REPEAT_DELAY_MS 400
#define BS_REPEAT_RATE_HZ 8
#define BS_REPEAT_FAST_RATE_HZ 16
#define BS_REPEAT_FAST_AFTER_MS 2000
#define BS_LONG_PRESS_MS 500

/* Notices */
#define BS_NOTICE_TOAST_MS 8000
#define BS_NOTICE_MAX 32 /* more than this are dropped (oldest kept); nothing honest raises that many */

/* Catalog Source HTTP */
#define BS_HTTP_TIMEOUT_MS 10000
#define BS_HTTP_CATALOG_TIMEOUT_MS 120000 /* whole-catalog fetches (/movie) can be tens of MB */

/* App Core / screens */
#define BS_POSTER_GRID_COLUMNS 7 /* Movies and Series grids (visual reference: ~7 per row) */

/* Source checks and `bigscreen paths` */
#define BS_SAMPLE_SERIES_TRIES 3        /* Series asked for an Episode file per root folder */
#define BS_PATHS_SEARCH_MAX_DEPTH 6     /* folders below --share-root searched */
#define BS_PATHS_SEARCH_MAX_DIRS 20000  /* folders listed before giving up */

#endif
