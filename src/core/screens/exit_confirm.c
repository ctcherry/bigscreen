/*
 * "Exit bigscreen?": an overlay pushed over a section when Back is pressed
 * on the rail. Two buttons, No first and focused (a stray OK never quits).
 * Back means No. Yes asks the loop to quit through the Screen Model.
 */
#include <stdlib.h>

#include "core/core_internal.h"
#include "core/screens/screen.h"
#include "core/util.h"

enum { BTN_NO, BTN_YES };

typedef struct confirm_state {
    int focus;
} confirm_state;

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    screen->state = bs_xcalloc(1, sizeof(confirm_state));
}

static void leave(bs_core *core, bs_screen *screen)
{
    free(screen->state);
    screen->state = NULL;
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    confirm_state *c = screen->state;
    switch (event->action) {
    case BS_ACTION_LEFT:
        c->focus = BTN_NO;
        return true;
    case BS_ACTION_RIGHT:
        c->focus = BTN_YES;
        return true;
    case BS_ACTION_BACK:
        bs_core_pop_screen(core);
        return true;
    case BS_ACTION_SELECT:
        if (c->focus == BTN_YES)
            bs_core_request_quit(core);
        else
            bs_core_pop_screen(core);
        return true;
    case BS_ACTION_UP:
    case BS_ACTION_DOWN:
        return true; /* nothing above or below; never wraps */
    default:
        return false;
    }
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const confirm_state *c = screen->state;
    bs_model_set_overlay_title(model, "Exit bigscreen?");
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, "Exit bigscreen?", 0);
    static const char *const names[] = {"No", "Yes"};
    for (int i = 0; i < 2; i++) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%s", names[i]);
    }
    model->focus = (bs_focus){section, c->focus};
}

/* The mouse (ticket 23): a button (the core checked the index). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    if (kind != BS_SECTION_BUTTONS)
        return false;
    ((confirm_state *)screen->state)->focus = item;
    return true;
}

const bs_screen_ops bs_screen_exit_confirm = {
    .name = "exit_confirm",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .build_model = build_model,
    .overlay = true,
    .on_focus = on_focus,
};
