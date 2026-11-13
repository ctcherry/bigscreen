/*
 * The Movies and Series grids: one table-driven screen (poster_grid.c
 * defines both bs_screen_movies_grid and bs_screen_series_grid), with its
 * focus movement, the sort/filter header above the grid, and the letter
 * strip beside it (ticket 19).
 *
 * The grid has three zones. Focus is in the GRID (a poster), in the HEADER
 * (Sort, Unwatched only: reached with Up from the top row, Down comes
 * back) or on the letter STRIP (Right from the last column; Select jumps
 * and returns to the grid, Left or Back return without jumping). The strip
 * exists only while the grid is sorted A–Z.
 *
 * A grid screen keeps a bs_poster_grid as the FIRST member of its state, so
 * bs_poster_grid_letter_step and the Menu's hint can reach it through the
 * bs_screen alone.
 */
#ifndef BS_SCREENS_POSTER_GRID_H
#define BS_SCREENS_POSTER_GRID_H

#include <stdbool.h>

#include "core/action.h"
#include "core/library.h"
#include "core/screen_model.h"

typedef struct bs_core bs_core;
struct bs_screen;

/* The index focus moves to in a grid of `count` items, `cols` a row
 * (BS_POSTER_GRID_COLUMNS for the Movies and Series grids; Search's results
 * use fewer), or -1 at an edge (never wrapping). Down from a row whose
 * cell below is empty lands on the last item of the short last row. */
int bs_poster_grid_move(int focus, int count, int cols, bs_action action);

/* page_up / page_down (ticket 23): BS_GRID_PAGE_ROWS rows up or down in
 * the same column, stopping at the first or last row (the last item when
 * the last row is short); -1 when focus can't move. */
int bs_poster_grid_page(int focus, int count, int cols, bs_action action);

/* The letter strip's slots: '#' (slot 0), then A–Z. */
#define BS_LETTER_SLOTS 27
int bs_letter_slot(char letter); /* 0..26; anything but A–Z is slot 0 */
char bs_letter_of_slot(int slot);

/* The index a jump to `slot` lands on, for items whose letters are
 * `letters[0..count)` in grid order: the first Title under that letter; if
 * there are none, the first Title under the next letter that has some; if
 * no letter after it has any, the first Title under the last letter that
 * does. -1 when count is 0. */
int bs_letter_jump_index(const char *letters, int count, int slot);

typedef enum bs_grid_zone {
    BS_GRID_ZONE_GRID,
    BS_GRID_ZONE_HEADER,
    BS_GRID_ZONE_STRIP,
} bs_grid_zone;

enum { BS_GRID_HEADER_SORT, BS_GRID_HEADER_UNWATCHED, BS_GRID_HEADER_ITEMS };

typedef struct bs_poster_grid {
    const char *pref_name; /* "movies" or "series": the row in grid_prefs */
    bs_grid_prefs prefs;
    bs_grid_zone zone;
    int focus;        /* index into the items, -1 when empty */
    int header_focus; /* BS_GRID_HEADER_* */
    int strip_focus;  /* slot */
    int count;
    char *letters; /* the items' letters, `count` of them (not terminated) */
} bs_poster_grid;

/* Starts with the remembered prefs of `pref_name`. */
void bs_poster_grid_init(bs_core *core, bs_poster_grid *pg, const char *pref_name);
void bs_poster_grid_free(bs_poster_grid *pg);
/* After (re)loading the items: `count` of them with their letters (copied)
 * and `focus` the index to keep (-1 for none; clamped). Fixes up the zone:
 * with nothing to focus, focus is on the header's filter. */
void bs_poster_grid_set_items(bs_poster_grid *pg, const char *letters, int count, int focus);

bool bs_poster_grid_header_visible(const bs_poster_grid *pg);
bool bs_poster_grid_strip_visible(const bs_poster_grid *pg);

typedef enum bs_grid_result {
    BS_GRID_IGNORED,       /* not for the grid; the core goes on (rail, Menu) */
    BS_GRID_HANDLED,       /* focus or zone moved */
    BS_GRID_PREFS_CHANGED, /* sort or filter changed and is saved: the screen reloads its items */
} bs_grid_result;

/* Every Action except Select on a poster (the screen opens the page): moves
 * focus between posters, header and strip, changes and saves the prefs. */
bs_grid_result bs_poster_grid_on_action(bs_core *core, bs_poster_grid *pg, bs_action action);

/* LT/RT (ticket 23): moves focus to the first Title under the previous
 * (-1) or next (+1) letter that has any, back in the grid. False when the
 * screen is not a poster grid, it isn't sorted A–Z, or there is no such
 * letter. The caller refreshes the Screen Model. */
bool bs_poster_grid_letter_step(struct bs_screen *screen, int step);

/* The mouse (ticket 23): focus on `item` of the header (BUTTONS), the
 * grid or the strip. False for anything else or out of range. */
bool bs_poster_grid_focus(bs_poster_grid *pg, bs_section_kind kind, int item);

/* The Menu's "Sort and filter" row: offered while the content screen is a
 * poster grid; running it moves focus to that grid's header. */
bool bs_poster_grid_content_is_grid(const bs_core *core);
void bs_poster_grid_focus_header(bs_core *core);

/* ---- Screen Model ------------------------------------------------------------- */

/* Adds the header section (when visible) before the grid's; returns its
 * index or -1. */
int bs_poster_grid_model_header(bs_screen_model *model, const bs_poster_grid *pg);
/* Adds the strip section (when visible) after the grid's; returns its index
 * or -1. */
int bs_poster_grid_model_strip(bs_screen_model *model, const bs_poster_grid *pg);
/* The empty sentence of the grid section: `plain` ("No Movies yet") when
 * nothing is filtered, else "You've watched every <noun> here" (`noun` is
 * "Movie" or "Series") and a hint that Menu changes the filter. */
void bs_poster_grid_model_empty(bs_screen_model *model, int grid_section, const bs_poster_grid *pg, const char *noun,
                                const char *plain);
/* Sets model->focus for whichever zone has it (-1 for sections not added). */
void bs_poster_grid_model_focus(bs_screen_model *model, const bs_poster_grid *pg, int header, int grid, int strip);

#endif
