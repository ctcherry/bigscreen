/*
 * The confirm dialog (exit_confirm.h): "Exit bigscreen?", an overlay pushed
 * over a section when Back is pressed on the rail, and "Stop watching?",
 * pushed over the playback screen (ticket 68). Two buttons, the safe one
 * first and focused (a stray OK never quits or stops). Back means the safe
 * one. Exit's Yes asks the loop to quit through the Screen Model; Stop's
 * answers go to the Playback Controller.
 */
#include <stdlib.h>

#include "core/core_internal.h"
#include "core/playback.h"
#include "core/screens/exit_confirm.h"
#include "core/screens/screen.h"
#include "core/util.h"

enum { BTN_NO, BTN_YES };

static const struct {
    const char *title;
    const char *labels[2]; /* BTN_NO, BTN_YES */
} texts[] = {
    [BS_CONFIRM_EXIT] = {"Exit bigscreen?", {"No", "Yes"}},
    [BS_CONFIRM_STOP] = {"Stop watching?", {"Keep watching", "Stop"}},
};

typedef struct confirm_state {
    bs_confirm_kind kind;
    int focus;
} confirm_state;

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    confirm_state *c = bs_xcalloc(1, sizeof(confirm_state));
    const bs_confirm_params *p = params;
    c->kind = p ? p->kind : BS_CONFIRM_EXIT;
    screen->state = c;
}

static void leave(bs_core *core, bs_screen *screen)
{
    confirm_state *c = screen->state;
    if (c->kind == BS_CONFIRM_STOP)
        bs_playback_stop_closed(bs_core_playback(core));
    free(c);
    screen->state = NULL;
}

/* Pops the dialog and does what the answer asks. */
static void answer(bs_core *core, const confirm_state *c, bool yes)
{
    if (c->kind == BS_CONFIRM_STOP) {
        bs_playback_answer_stop(core, bs_core_playback(core), yes);
    } else if (yes) {
        bs_core_request_quit(core);
    } else {
        bs_core_pop_screen(core);
    }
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
        answer(core, c, false);
        return true;
    case BS_ACTION_SELECT:
        answer(core, c, c->focus == BTN_YES);
        return true;
    case BS_ACTION_PLAY_PAUSE: {
        /* Decided before answer(): it pops the dialog and frees c. */
        bool stop = c->kind == BS_CONFIRM_STOP;
        if (stop)
            answer(core, c, false); /* the remote's Play: watch on */
        return stop;
    }
    case BS_ACTION_UP:
    case BS_ACTION_DOWN:
        return true; /* nothing above or below; never wraps */
    default:
        /* Over a film, nothing else reaches the playback screen or opens
         * over it (a second stop doesn't answer). */
        return c->kind == BS_CONFIRM_STOP;
    }
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const confirm_state *c = screen->state;
    const char *title = texts[c->kind].title;
    bs_model_set_overlay_title(model, "%s", title);
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, title, 0);
    for (int i = 0; i < 2; i++) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%s", texts[c->kind].labels[i]);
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
