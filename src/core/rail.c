#include "core/rail.h"

#include "core/core_internal.h"
#include "core/screens/screen.h"

static const char *const labels[BS_RAIL_ENTRY_COUNT] = {
    [BS_RAIL_HOME] = "Home",
    [BS_RAIL_MOVIES] = "Movies",
    [BS_RAIL_SERIES] = "Series",
    [BS_RAIL_SEARCH] = "Search",
};

bs_screen_kind bs_rail_screen_for(bs_rail_section section)
{
    switch (section) {
    case BS_RAIL_HOME:
        return BS_SCREEN_home;
    case BS_RAIL_SERIES:
        return BS_SCREEN_series_grid;
    case BS_RAIL_SEARCH:
        return BS_SCREEN_search;
    case BS_RAIL_MOVIES:
    default:
        return BS_SCREEN_movies_grid;
    }
}

/* The rail's entries are the sections, then, only while there are Notices,
 * a last "N notices" entry (index BS_RAIL_ENTRY_COUNT) that opens the
 * Notices page. */
static int entry_count(const bs_core *core)
{
    return BS_RAIL_ENTRY_COUNT + (bs_notices_count(bs_core_notices(core)) > 0 ? 1 : 0);
}

/* The Household opened the section showing now (Windows ticket 54). */
static void opened(bs_core *core)
{
    bs_screen *top = bs_core_top_screen(core);
    if (top && bs_core_screen_depth(core) == 1 && bs_screen_table[top->kind]->on_opened)
        bs_screen_table[top->kind]->on_opened(core, top);
}

void bs_rail_select(bs_core *core, bs_rail *rail, bs_rail_section section)
{
    rail->focused = false;
    if ((int)section != rail->current || bs_core_screen_depth(core) != 1) {
        rail->current = (int)section;
        bs_core_switch_section(core, bs_rail_screen_for(section));
    }
    opened(core);
}

void bs_rail_open_search(bs_core *core, bs_rail *rail)
{
    if (rail->current != BS_RAIL_SEARCH) {
        rail->search_back = true;
        rail->search_back_to = rail->current;
    }
    bs_rail_select(core, rail, BS_RAIL_SEARCH);
}

/* An overlay (Exit confirm, Menu) has the input; the rail waits beneath. */
static bool confirm_on_top(const bs_core *core) { return bs_core_overlay_on_top(core); }

bool bs_rail_on_action_before(bs_core *core, bs_rail *rail, const bs_action_event *event)
{
    if (!rail->focused || confirm_on_top(core))
        return false;
    if (rail->cursor >= entry_count(core)) /* the notices went away under it */
        rail->cursor = entry_count(core) - 1;
    switch (event->action) {
    case BS_ACTION_UP:
        if (rail->cursor > 0)
            rail->cursor--;
        return true;
    case BS_ACTION_DOWN:
        if (rail->cursor < entry_count(core) - 1)
            rail->cursor++;
        return true;
    case BS_ACTION_RIGHT:
        /* Nothing to the right on an empty Home: the rail keeps focus. */
        if (bs_core_root_has_focus_target(core))
            rail->focused = false;
        return true;
    case BS_ACTION_SELECT:
        rail->focused = false;
        if (rail->cursor == BS_RAIL_ENTRY_COUNT) {
            bs_core_push_screen(core, BS_SCREEN_notices_page, NULL);
            return true;
        }
        rail->search_back = false;
        if (rail->cursor != rail->current) {
            rail->current = rail->cursor;
            bs_core_switch_section(core, bs_rail_screen_for((bs_rail_section)rail->current));
        }
        opened(core);
        return true;
    case BS_ACTION_BACK:
        bs_core_push_screen(core, BS_SCREEN_exit_confirm, NULL);
        return true;
    case BS_ACTION_LEFT:
        return true; /* nowhere to go, and never wraps */
    case BS_ACTION_PAGE_UP:
    case BS_ACTION_PAGE_DOWN:
        return true; /* the hidden content is not paged under the rail (CS-9) */
    case BS_ACTION_FIRST: /* the rail's first / last entry (CS-4) */
    case BS_ACTION_LAST:
        rail->cursor = bs_action_list_end(event->action, entry_count(core));
        return true;
    default:
        return false;
    }
}

bool bs_rail_focus(bs_core *core, bs_rail *rail, int entry)
{
    if (!bs_core_rail_present(core) || confirm_on_top(core) || bs_core_screen_depth(core) != 1 || entry < 0 || entry >= entry_count(core))
        return false;
    rail->focused = true;
    rail->cursor = entry;
    return true;
}

bool bs_rail_activate(bs_core *core, bs_rail *rail, int entry)
{
    if (!bs_core_rail_present(core) || confirm_on_top(core) || entry < 0 || entry >= entry_count(core))
        return false;
    /* The rail is drawn over pages: its Notices entry is a click away
     * while that page is open, and a second page would need a second Back
     * (CS-11). */
    if (entry == BS_RAIL_ENTRY_COUNT && bs_core_top_kind(core) == BS_SCREEN_notices_page)
        return false;
    rail->focused = false;
    if (entry == BS_RAIL_ENTRY_COUNT) {
        bs_core_push_screen(core, BS_SCREEN_notices_page, NULL);
    } else {
        rail->search_back = false;
        bs_rail_select(core, rail, (bs_rail_section)entry);
    }
    bs_core_rail_if_nothing_to_focus(core); /* an empty Home keeps the rail (CS-5) */
    return true;
}

bool bs_rail_on_action_declined(bs_core *core, bs_rail *rail, const bs_action_event *event)
{
    /* Only a section's root screen has the rail beside it. */
    if (rail->focused || bs_core_screen_depth(core) != 1)
        return false;
    if (event->action != BS_ACTION_LEFT && event->action != BS_ACTION_BACK)
        return false;
    /* Back on Search opened with "/": back where "/" was pressed. */
    if (event->action == BS_ACTION_BACK && rail->current == BS_RAIL_SEARCH && rail->search_back) {
        rail->search_back = false;
        bs_rail_select(core, rail, (bs_rail_section)rail->search_back_to);
        return true;
    }
    rail->focused = true;
    rail->cursor = rail->current;
    return true;
}

void bs_rail_build_model(const bs_core *core, const bs_rail *rail, bs_screen_model *model)
{
    bool holds_focus = rail->focused && !confirm_on_top(core);
    bs_model_rail *out = &model->rail;
    for (int i = 0; i < BS_RAIL_ENTRY_COUNT; i++)
        out->labels[i] = labels[i];
    out->current = rail->current;
    out->focused = holds_focus;
    out->focus_entry = holds_focus ? (rail->cursor < entry_count(core) ? rail->cursor : entry_count(core) - 1) : -1;
    out->expanded = holds_focus;
    out->present = bs_core_rail_present(core);
    if (holds_focus)
        model->focus = (bs_focus){-1, -1};
}
