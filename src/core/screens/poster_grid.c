#include "core/screens/poster_grid.h"

#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/log.h"
#include "core/screens/screen.h"
#include "core/store/state.h"
#include "core/tunables.h"
#include "core/util.h"

int bs_poster_grid_move(int focus, int count, int cols, bs_action action)
{
    int col = focus % cols;
    switch (action) {
    case BS_ACTION_LEFT:
        return col > 0 ? focus - 1 : -1;
    case BS_ACTION_RIGHT:
        return col < cols - 1 && focus + 1 < count ? focus + 1 : -1;
    case BS_ACTION_UP:
        return focus >= cols ? focus - cols : -1;
    case BS_ACTION_DOWN:
        if (focus + cols < count)
            return focus + cols;
        /* The last row is short: go to its last poster. */
        return focus / cols < (count - 1) / cols ? count - 1 : -1;
    default:
        return -1;
    }
}

/* ---- Letters ------------------------------------------------------------------ */

int bs_letter_slot(char letter) { return letter >= 'A' && letter <= 'Z' ? letter - 'A' + 1 : 0; }

char bs_letter_of_slot(int slot) { return slot >= 1 && slot < BS_LETTER_SLOTS ? (char)('A' + slot - 1) : '#'; }

/* The first item filed under `slot`, or -1. */
static int first_in_slot(const char *letters, int count, int slot)
{
    for (int i = 0; i < count; i++)
        if (bs_letter_slot(letters[i]) == slot)
            return i;
    return -1;
}

int bs_letter_jump_index(const char *letters, int count, int slot)
{
    if (count <= 0)
        return -1;
    if (slot < 0)
        slot = 0;
    for (int s = slot; s < BS_LETTER_SLOTS; s++) {
        int at = first_in_slot(letters, count, s);
        if (at >= 0)
            return at;
    }
    for (int s = slot - 1; s >= 0; s--) {
        int at = first_in_slot(letters, count, s);
        if (at >= 0)
            return at;
    }
    return count - 1;
}

/* ---- State ---------------------------------------------------------------------- */

void bs_poster_grid_init(bs_core *core, bs_poster_grid *pg, const char *pref_name)
{
    *pg = (bs_poster_grid){.pref_name = pref_name, .focus = -1};
    pg->prefs = bs_library_grid_prefs(bs_core_library_db(core), pref_name);
}

void bs_poster_grid_free(bs_poster_grid *pg)
{
    free(pg->letters);
    pg->letters = NULL;
}

bool bs_poster_grid_header_visible(const bs_poster_grid *pg) { return pg->count > 0 || pg->prefs.unwatched_only; }

bool bs_poster_grid_strip_visible(const bs_poster_grid *pg) { return pg->count > 0 && pg->prefs.sort == BS_SORT_AZ; }

void bs_poster_grid_set_items(bs_poster_grid *pg, const char *letters, int count, int focus)
{
    free(pg->letters);
    pg->letters = count > 0 ? bs_xmalloc((size_t)count) : NULL;
    if (count > 0)
        memcpy(pg->letters, letters, (size_t)count);
    pg->count = count;
    pg->focus = count == 0 ? -1 : focus < 0 ? 0 : focus >= count ? count - 1 : focus;
    if (pg->count == 0 && bs_poster_grid_header_visible(pg)) {
        /* Focus goes to the header, and where it already was stays (Sort
         * after a sort; CS-13). */
        if (pg->zone != BS_GRID_ZONE_HEADER) {
            pg->zone = BS_GRID_ZONE_HEADER;
            pg->header_focus = BS_GRID_HEADER_UNWATCHED;
        }
    } else if (pg->count == 0 || (pg->zone == BS_GRID_ZONE_STRIP && !bs_poster_grid_strip_visible(pg))) {
        pg->zone = BS_GRID_ZONE_GRID;
    }
}

/* ---- Actions ---------------------------------------------------------------------- */

static void save_prefs(bs_core *core, const bs_poster_grid *pg)
{
    char *error = NULL;
    if (!bs_state_save_grid_prefs(bs_core_library_db(core), pg->pref_name, pg->prefs, &error)) {
        BS_LOG_E("core", "%s", error);
        free(error);
    }
}

int bs_poster_grid_page(int focus, int count, int cols, bs_action action)
{
    if (focus < 0 || count <= 0 || cols <= 0)
        return -1;
    int rows = BS_GRID_PAGE_ROWS;
    int next;
    if (action == BS_ACTION_PAGE_UP) {
        next = focus - rows * cols;
        while (next < 0)
            next += cols; /* the top row, same column */
    } else if (action == BS_ACTION_PAGE_DOWN) {
        next = focus + rows * cols;
        int last_row = (count - 1) / cols;
        if (next / cols > last_row)
            next = last_row * cols + focus % cols;
        if (next >= count)
            next = count - 1;
    } else {
        return -1;
    }
    return next == focus ? -1 : next;
}

static bs_grid_result on_grid(bs_poster_grid *pg, bs_action action)
{
    if (pg->focus < 0)
        return BS_GRID_IGNORED;
    if (action == BS_ACTION_PAGE_UP || action == BS_ACTION_PAGE_DOWN) {
        int next = bs_poster_grid_page(pg->focus, pg->count, BS_POSTER_GRID_COLUMNS, action);
        if (next < 0)
            return BS_GRID_IGNORED; /* at the edge: nothing changes */
        pg->focus = next;
        return BS_GRID_HANDLED;
    }
    if (bs_action_is_direction(action)) {
        int next = bs_poster_grid_move(pg->focus, pg->count, BS_POSTER_GRID_COLUMNS, action);
        if (next >= 0) {
            pg->focus = next;
            return BS_GRID_HANDLED;
        }
        if (action == BS_ACTION_UP && bs_poster_grid_header_visible(pg)) {
            pg->zone = BS_GRID_ZONE_HEADER;
            return BS_GRID_HANDLED;
        }
        if (action == BS_ACTION_RIGHT && bs_poster_grid_strip_visible(pg)) {
            pg->zone = BS_GRID_ZONE_STRIP;
            pg->strip_focus = bs_letter_slot(pg->letters[pg->focus]);
            return BS_GRID_HANDLED;
        }
    }
    return BS_GRID_IGNORED;
}

static bs_grid_result on_header(bs_core *core, bs_poster_grid *pg, bs_action action)
{
    switch (action) {
    case BS_ACTION_LEFT:
        if (pg->header_focus == 0)
            return BS_GRID_IGNORED; /* the rail */
        pg->header_focus--;
        return BS_GRID_HANDLED;
    case BS_ACTION_RIGHT:
        if (pg->header_focus < BS_GRID_HEADER_ITEMS - 1)
            pg->header_focus++;
        return BS_GRID_HANDLED;
    case BS_ACTION_DOWN:
        if (pg->count > 0)
            pg->zone = BS_GRID_ZONE_GRID;
        return BS_GRID_HANDLED;
    case BS_ACTION_UP:
        return BS_GRID_HANDLED;
    case BS_ACTION_SELECT:
        if (pg->header_focus == BS_GRID_HEADER_SORT)
            pg->prefs.sort = (bs_grid_sort)((pg->prefs.sort + 1) % BS_SORT_COUNT);
        else
            pg->prefs.unwatched_only = !pg->prefs.unwatched_only;
        save_prefs(core, pg);
        return BS_GRID_PREFS_CHANGED;
    default:
        return BS_GRID_IGNORED;
    }
}

static bs_grid_result on_strip(bs_poster_grid *pg, bs_action action)
{
    switch (action) {
    case BS_ACTION_UP:
        if (pg->strip_focus > 0)
            pg->strip_focus--;
        return BS_GRID_HANDLED;
    case BS_ACTION_DOWN:
        if (pg->strip_focus < BS_LETTER_SLOTS - 1)
            pg->strip_focus++;
        return BS_GRID_HANDLED;
    case BS_ACTION_RIGHT:
        return BS_GRID_HANDLED; /* the edge of the screen */
    case BS_ACTION_LEFT:
    case BS_ACTION_BACK:
        pg->zone = BS_GRID_ZONE_GRID;
        return BS_GRID_HANDLED;
    case BS_ACTION_SELECT: {
        int at = bs_letter_jump_index(pg->letters, pg->count, pg->strip_focus);
        if (at >= 0)
            pg->focus = at;
        pg->zone = BS_GRID_ZONE_GRID;
        return BS_GRID_HANDLED;
    }
    default:
        return BS_GRID_IGNORED;
    }
}

bs_grid_result bs_poster_grid_on_action(bs_core *core, bs_poster_grid *pg, bs_action action)
{
    /* Menu on an empty, filtered grid: the hint says it turns the filter off. */
    if (action == BS_ACTION_MENU) {
        if (pg->count > 0 || !pg->prefs.unwatched_only)
            return BS_GRID_IGNORED;
        pg->prefs.unwatched_only = false;
        save_prefs(core, pg);
        return BS_GRID_PREFS_CHANGED;
    }
    switch (pg->zone) {
    case BS_GRID_ZONE_HEADER:
        return on_header(core, pg, action);
    case BS_GRID_ZONE_STRIP:
        return on_strip(pg, action);
    case BS_GRID_ZONE_GRID:
    default:
        return on_grid(pg, action);
    }
}

/* ---- Reaching a grid from outside ------------------------------------------------------ */

static bs_poster_grid *grid_of_screen(const struct bs_screen *screen)
{
    if (!screen || (screen->kind != BS_SCREEN_movies_grid && screen->kind != BS_SCREEN_series_grid))
        return NULL;
    return screen->state;
}

bool bs_poster_grid_letter_step(struct bs_screen *screen, int step)
{
    bs_poster_grid *pg = grid_of_screen(screen);
    if (!pg || !bs_poster_grid_strip_visible(pg) || pg->focus < 0 || step == 0)
        return false;
    int dir = step < 0 ? -1 : 1;
    for (int s = bs_letter_slot(pg->letters[pg->focus]) + dir; s >= 0 && s < BS_LETTER_SLOTS; s += dir) {
        int at = first_in_slot(pg->letters, pg->count, s);
        if (at >= 0) {
            pg->focus = at;
            pg->zone = BS_GRID_ZONE_GRID;
            return true;
        }
    }
    return false;
}

bool bs_poster_grid_focus(bs_poster_grid *pg, bs_section_kind kind, int item)
{
    switch (kind) {
    case BS_SECTION_BUTTONS:
        if (!bs_poster_grid_header_visible(pg) || item < 0 || item >= BS_GRID_HEADER_ITEMS)
            return false;
        pg->zone = BS_GRID_ZONE_HEADER;
        pg->header_focus = item;
        return true;
    case BS_SECTION_GRID:
        if (item < 0 || item >= pg->count)
            return false;
        pg->zone = BS_GRID_ZONE_GRID;
        pg->focus = item;
        return true;
    case BS_SECTION_LETTER_STRIP:
        if (!bs_poster_grid_strip_visible(pg) || item < 0 || item >= BS_LETTER_SLOTS)
            return false;
        pg->zone = BS_GRID_ZONE_STRIP;
        pg->strip_focus = item;
        return true;
    default:
        return false;
    }
}

bool bs_poster_grid_content_is_grid(const bs_core *core) { return grid_of_screen(bs_core_content_screen(core)) != NULL; }

void bs_poster_grid_focus_header(bs_core *core)
{
    bs_poster_grid *pg = grid_of_screen(bs_core_content_screen(core));
    if (pg && bs_poster_grid_header_visible(pg)) {
        pg->zone = BS_GRID_ZONE_HEADER;
        pg->header_focus = BS_GRID_HEADER_SORT;
        bs_core_model_changed(core); /* rebuilds the model; no data changed (X-5) */
    }
}

/* ---- Screen Model ------------------------------------------------------------------------ */

int bs_poster_grid_model_header(bs_screen_model *model, const bs_poster_grid *pg)
{
    if (!bs_poster_grid_header_visible(pg))
        return -1;
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    bs_model_item *sort = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
    bs_model_item_set_line(sort, 0, "Sort");
    bs_model_item_set_line(sort, 1, "%s", bs_grid_sort_label(pg->prefs.sort));
    bs_model_item *filter = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
    bs_model_item_set_line(filter, 0, "Unwatched only");
    bs_model_item_set_line(filter, 1, "%s", pg->prefs.unwatched_only ? "On" : "Off");
    filter->selected = pg->prefs.unwatched_only;
    return section;
}

int bs_poster_grid_model_strip(bs_screen_model *model, const bs_poster_grid *pg)
{
    if (!bs_poster_grid_strip_visible(pg))
        return -1;
    bool present[BS_LETTER_SLOTS] = {false};
    for (int i = 0; i < pg->count; i++)
        present[bs_letter_slot(pg->letters[i])] = true;
    int current = pg->focus >= 0 ? bs_letter_slot(pg->letters[pg->focus]) : -1;
    int section = bs_model_add_section(model, BS_SECTION_LETTER_STRIP, NULL, 0);
    for (int s = 0; s < BS_LETTER_SLOTS; s++) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%c", bs_letter_of_slot(s));
        item->disabled = !present[s];
        item->selected = s == current;
    }
    return section;
}

void bs_poster_grid_model_empty(bs_screen_model *model, int grid_section, const bs_poster_grid *pg, const char *noun,
                                const char *plain)
{
    if (pg->prefs.unwatched_only) {
        char *text = bs_xasprintf("You've watched every %s here", noun);
        bs_model_section_set_empty_text(model, grid_section, text);
        free(text);
        bs_model_section_set_empty_hint(model, grid_section, "Press Menu to turn the Unwatched filter off");
    } else {
        bs_model_section_set_empty_text(model, grid_section, plain);
    }
}

void bs_poster_grid_model_focus(bs_screen_model *model, const bs_poster_grid *pg, int header, int grid, int strip)
{
    model->focus = (bs_focus){-1, -1};
    if (pg->zone == BS_GRID_ZONE_HEADER && header >= 0)
        model->focus = (bs_focus){header, pg->header_focus};
    else if (pg->zone == BS_GRID_ZONE_STRIP && strip >= 0)
        model->focus = (bs_focus){strip, pg->strip_focus};
    else if (pg->focus >= 0)
        model->focus = (bs_focus){grid, pg->focus};
}
