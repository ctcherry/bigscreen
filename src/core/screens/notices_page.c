/*
 * The Notices page: a plain list of the active Notices, each with its one
 * sentence (which names the fix). Opened from the rail's "N notices" entry.
 * Up/Down move; Menu offers Dismiss for the focused one (core/menu.c);
 * Back returns to where the rail entry was opened from. It reads the
 * Notices live, so one that clears itself disappears from the list.
 */
#include <stdlib.h>

#include "core/core_internal.h"
#include "core/screens/screen.h"
#include "core/util.h"

typedef struct notices_state {
    int focus;
} notices_state;

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    screen->state = bs_xcalloc(1, sizeof(notices_state));
}

static void leave(bs_core *core, bs_screen *screen)
{
    free(screen->state);
    screen->state = NULL;
}

static void on_data_changed(bs_core *core, bs_screen *screen)
{
    notices_state *n = screen->state;
    int count = (int)bs_notices_count(bs_core_notices(core));
    if (n->focus >= count)
        n->focus = count - 1;
    if (n->focus < 0)
        n->focus = 0;
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    notices_state *n = screen->state;
    /* Notices clear themselves without telling the screens: the stored
     * focus may be past the last (CS-10). */
    on_data_changed(core, screen);
    int count = (int)bs_notices_count(bs_core_notices(core));
    switch (event->action) {
    case BS_ACTION_UP:
        if (n->focus > 0)
            n->focus--;
        return true;
    case BS_ACTION_DOWN:
        if (n->focus + 1 < count)
            n->focus++;
        return true;
    case BS_ACTION_LEFT:
    case BS_ACTION_RIGHT:
    case BS_ACTION_SELECT:
        return true; /* nothing to open: the sentence says what to do */
    default:
        return false; /* Back pops; Menu offers Dismiss */
    }
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const notices_state *n = screen->state;
    const bs_notices *notices = bs_core_notices(core);
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, "Notices", 0);
    bs_model_section_set_empty_text(model, section, "No notices");
    size_t count = bs_notices_count(notices);
    for (size_t i = 0; i < count; i++) {
        bs_model_item *item =
            bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NOTICE, bs_notices_key_at(notices, i));
        bs_model_item_set_line(item, 0, "%s", bs_notices_sentence_at(notices, i));
    }
    model->focus = count ? (bs_focus){section, n->focus < (int)count ? n->focus : (int)count - 1} : (bs_focus){-1, -1};
}

/* The mouse (ticket 23): a button (the core checked the index). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    if (kind != BS_SECTION_BUTTONS)
        return false;
    ((notices_state *)screen->state)->focus = item;
    return true;
}

const bs_screen_ops bs_screen_notices_page = {
    .name = "notices_page",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .reloads_on = BS_CHANGE_NOTICES,
    .build_model = build_model,
    .on_focus = on_focus,
};
