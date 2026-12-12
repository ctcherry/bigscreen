/*
 * Code-only tunables: the hard-coded values the spec names, in one place.
 * Config-file values and their defaults live in config.c instead.
 * Add new constants here, grouped by the module that owns them.
 */
#ifndef BS_TUNABLES_H
#define BS_TUNABLES_H

/* A number macro as text, for a sentence built from its constant. */
#define BS_STR_(x) #x
#define BS_STR(x) BS_STR_(x)

/* Library Rules */
#define BS_RESUME_MIN_MS (2 * 60 * 1000)          /* Resume Point needs 2 min ... */
#define BS_RESUME_MIN_FRACTION 0.05               /* ... or 5%, whichever is smaller */
#define BS_NEXT_UP_WINDOW_DAYS 183                /* watched in the last 6 months */
#define BS_RECENTLY_ADDED_WINDOW_DAYS 30
#define BS_HOME_ROW_CAP 20

/* Playback Controller */
#define BS_RESUME_REWIND_MS 5000 /* resume starts this far before the Resume Point, on purpose */
#define BS_OVERLAY_HIDE_MS 4000
#define BS_INFO_REFRESH_MS 1000 /* the Info Panel asks the Player for its stats this often */
#define BS_SEEK_STEP_MS 10000
#define BS_BURN_IN_DIM_MS (5 * 60 * 1000)
#define BS_BURN_IN_STOP_MS (30 * 60 * 1000)
/* The hung-share waits (ticket 21): a start check or a load with no answer
 * shows "Waiting for the Media Share…" after BS_PB_WAIT_SHOWN_MS and gives
 * up as Media Share unavailable at BS_PB_WAIT_GIVE_UP_MS; the watchdog on
 * a playing file uses the same two. The give-up is also written in seconds,
 * because the log line names it. */
#define BS_PB_WAIT_SHOWN_MS 5000
#define BS_PB_WAIT_GIVE_UP_S 60
#define BS_PB_WAIT_GIVE_UP_MS (BS_PB_WAIT_GIVE_UP_S * 1000)
/* An end of file this far before the end, and short of this percent of the
 * duration, is early (ticket 21): the stream was cut, not finished. */
#define BS_PB_EARLY_END_MS 10000
#define BS_PB_EARLY_END_PERCENT 95
/* Resume Points are saved this often while playing (spec: "about every
 * 10 s"). */
#define BS_PB_SAVE_INTERVAL_MS 10000

/* Display Mode Switcher (the re-lock delays are config) */
#define BS_DISPLAY_RATE_STRICT 0.0005    /* 0.05%: tells 23.976 from 24 and 59.94 from 60 */
#define BS_DISPLAY_RATE_LOOSE 0.005      /* 0.5%: an estimated frame rate */
#define BS_DISPLAY_RATE_MAX_MULTIPLE 5   /* a display rate up to 5x the frame rate matches */
#define BS_DISPLAY_ANSWER_TIMEOUT_MS 10000 /* no applied()/failed() by then: play at the current rate */
/* Display loss (ticket 17): the Display counts as gone only after this
 * long absent (outside a switch and its Settle hold, where removals are
 * ignored). The hardware checklist times real hotplug blips against it. */
#define BS_DISPLAY_LOSS_GRACE_MS 2000
/* The mode changed under us (ticket 241): the switch is asked again at
 * most this many times per file; past it the mode stays as the system set
 * it, and mpv is told the rate. */
#define BS_DISPLAY_MODE_RESWITCH_MAX 2
/* Not presenting (UL-3, playback_presenting.c): the output shows nothing
 * for this long and a playing film pauses; presenting again counts once it
 * has lasted BS_PRESENTING_AGAIN_MS (a compositor may answer the odd frame
 * callback to a dark output). */
#define BS_NOT_PRESENTING_GRACE_MS 5000
#define BS_PRESENTING_AGAIN_MS 1000
/* Playback Overlay and seeking (ticket 12). BS_OVERLAY_HIDE_MS,
 * BS_SEEK_STEP_MS and the burn-in timers are above; the hold threshold is
 * the Input Mapper's BS_REPEAT_DELAY_MS, and the scrub steps at
 * BS_REPEAT_RATE_HZ. */
#define BS_SEEK_BIG_STEP_MS 60000          /* Shift+tap, LB/RB and FF/RW taps */
#define BS_SCRUB_MAX_FRACTION 0.01         /* hold: steps grow from 10 s to ~1% of the runtime ... */
#define BS_SCRUB_RAMP_STEPS 16             /* ... over this many steps (2 s at 8/s) */
#define BS_SCRUB_FAST_FRACTION 0.05        /* Shift-hold, LB/RB and FF/RW hold: ~5% per step */
#define BS_SCRUB_FAST_UNKNOWN_MS 60000     /* ... or this with no duration */
#define BS_MINI_BAR_MS 2000                /* the mini progress bar after a seek with the overlay hidden */
#define BS_SEEK_SETTLE_MS 3000             /* a seek's target stands for the position until time-pos catches up */
#define BS_SEEK_END_MARGIN_MS 1000         /* seeks stop this short of the end */
#define BS_CHAPTER_BACK_GRACE_MS 3000      /* prev_chapter past this into a chapter goes to its start */
#define BS_BURN_IN_DIM_OPACITY 0.3         /* the picture is drawn at ~30% when dimmed */
/* Auto-play (ticket 14). The credits fallback (DEFAULT_CREDITS_FALLBACK_MS
 * in config.c, 15 s; its countdown runs to the end of the file, ticket 48)
 * and "Still watching?" count are config. */
#define BS_AUTOPLAY_COUNTDOWN_MS 10000     /* the Next Episode prompt's countdown */
#define BS_CREDITS_MIN_FRACTION 0.5        /* a credits chapter, or the fallback, never before half the file */

/* bigscreen --check --files */
#define BS_FILE_CHECK_PROGRESS_EVERY 250 /* a progress line this often (4,171 files took 70 s on linuxbox) */

/* Input Mapper */
#define BS_REPEAT_DELAY_MS 400
#define BS_REPEAT_RATE_HZ 8
#define BS_REPEAT_FAST_RATE_HZ 16
#define BS_REPEAT_FAST_AFTER_MS 2000
#define BS_LONG_PRESS_MS 500

/* Mouse edge scroll on Home's rows (Windows ticket 47). Resting the
 * pointer in the strip at either end of a row scrolls it a card at a time;
 * hovering a card elsewhere only moves focus and never slides the row.
 * The zone is in canvas units (1920x1080), so it scales with the UI: 80 px
 * at 1080p, 160 px at 4K. 80 is about a fifth of a landscape card and two
 * fifths of a poster: easy to find on a TV from the couch, yet clear of
 * the cards' middles. The right zone sits on the screen's edge, where the
 * pointer stops, so it is easy to hit; the left one starts at the rail's
 * edge. The dwell lets a pointer cross a zone (on its way to the rail, or
 * between rows) without scrolling: a deliberate pass over 80 px takes well
 * under 0.4 s. Then one card per step, ~2.5 cards a second: slow enough to
 * read each card as it comes in, a 20-card row (BS_HOME_ROW_CAP) in ~8 s.
 * The same 400 ms as a held key's first repeat, so it feels the same. */
#define BS_EDGE_ZONE_W 80.0f  /* canvas units, from the row's end inwards */
#define BS_EDGE_DWELL_MS 400  /* resting this long in a zone starts the scroll */
#define BS_EDGE_STEP_MS 400   /* then a card this often while it rests there */

/* The keys overlay (Windows ticket 36): it closes by itself after this long
 * with no input. */
#define BS_HELP_TIMEOUT_MS 30000

/* Notices */
#define BS_NOTICE_TOAST_MS 8000
#define BS_NOTICE_MAX 32 /* more than this are dropped (oldest kept); nothing honest raises that many */

/* Catalog Source HTTP */
#define BS_HTTP_TIMEOUT_MS 10000
#define BS_HTTP_CATALOG_TIMEOUT_MS 120000 /* whole-catalog fetches (/movie) can be tens of MB */
#define BS_HTTP_ANSWERS_PER_TURN 2 /* answers delivered into the core per loop turn: a sweep's parses spread over frames */

/* Catalog Sync (ticket 17; the intervals are config) */
#define BS_HISTORY_OVERLAP_MS 60000       /* history/since reaches 1 min before the last good check, for clock skew */
#define BS_FIRST_LAUNCH_RETRY_S 30        /* "Getting your library…"'s failed variant retries this often ... */
#define BS_FIRST_LAUNCH_RETRY_MS (BS_FIRST_LAUNCH_RETRY_S * 1000) /* ... and says so, from the seconds */

/* The stores */
#define BS_DB_MMAP_BYTES (256 * 1024 * 1024) /* catalog.db / state.db are read through a memory map (address space, not memory) */
#define BS_DB_BUSY_TIMEOUT_MS 2000           /* a locked store is waited for this long before the call fails */

/* App Core / screens */
#define BS_POSTER_GRID_COLUMNS 7 /* Movies and Series grids (visual reference: ~7 per row) */
#define BS_SEARCH_INDEX_SLICE_TITLES 100 /* Titles read per tick: about 1 ms on the dev box */
#define BS_SEARCH_INDEX_RETRY_MS 5000    /* a rebuild that failed (a catalog read error) is tried again after this */
/* page_up / page_down (pad LB/RB, ticket 23): one screen of cards. The
 * grids show two whole rows (the third is cut by the screen's edge); Home's
 * rows show about four landscape cards. */
#define BS_GRID_PAGE_ROWS 2
#define BS_ROW_PAGE_CARDS 4

/* Source checks and `bigscreen paths` */
#define BS_SAMPLE_SERIES_TRIES 3        /* Series asked for an Episode file per root folder */
#define BS_PATHS_SEARCH_MAX_DEPTH 6     /* folders below --share-root searched */
#define BS_PATHS_SEARCH_MAX_DIRS 20000  /* folders listed before giving up */

#endif
