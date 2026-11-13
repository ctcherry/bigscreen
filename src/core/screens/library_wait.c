/* "Getting your library…"; see library_wait.h. */
#include "core/screens/library_wait.h"

#include <stdlib.h>

#include "core/core_internal.h"
#include "core/screens/screen.h"
#include "core/util.h"

enum { BTN_TRY_AGAIN, BTN_QUIT };

typedef struct wait_state {
    bs_ptr_list reasons; /* char *; empty = waiting */
    int focus;
} wait_state;

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    (void)core;
    (void)params;
    screen->state = bs_xcalloc(1, sizeof(wait_state));
}

static void leave(bs_core *core, bs_screen *screen)
{
    (void)core;
    wait_state *w = screen->state;
    bs_ptr_list_clear(&w->reasons, free);
    free(w);
    screen->state = NULL;
}

void bs_library_wait_set_failed(bs_screen *screen, const char *const *reasons, size_t count)
{
    wait_state *w = screen->state;
    if (!w->reasons.count)
        w->focus = BTN_TRY_AGAIN;
    bs_ptr_list_clear(&w->reasons, free);
    for (size_t i = 0; i < count; i++)
        bs_ptr_list_push(&w->reasons, bs_xstrdup(reasons[i]));
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    wait_state *w = screen->state;
    if (!w->reasons.count) {
        /* Waiting: nothing to choose; Back asks whether to exit. */
        if (event->action == BS_ACTION_BACK)
            bs_core_push_screen(core, BS_SCREEN_exit_confirm, NULL);
        return true;
    }
    switch (event->action) {
    case BS_ACTION_LEFT:
    case BS_ACTION_UP:
        w->focus = BTN_TRY_AGAIN;
        break;
    case BS_ACTION_RIGHT:
    case BS_ACTION_DOWN:
        w->focus = BTN_QUIT;
        break;
    case BS_ACTION_SELECT:
        if (w->focus == BTN_TRY_AGAIN)
            bs_core_request_retry(core);
        else
            bs_core_request_quit(core);
        break;
    case BS_ACTION_BACK:
        bs_core_request_quit(core);
        break;
    default:
        break;
    }
    return true; /* nothing else (the rail, the Menu) applies here */
}

static void add_text(bs_screen_model *model, int section, const char *text)
{
    bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
    bs_model_item_set_line(item, 0, "%s", text);
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    (void)core;
    const wait_state *w = screen->state;
    int text = bs_model_add_section(model, BS_SECTION_ROW, NULL, 0);
    if (!w->reasons.count) {
        add_text(model, text, BS_LIBRARY_WAIT_SENTENCE);
        add_text(model, text, BS_LIBRARY_WAIT_DETAIL);
        model->focus = (bs_focus){-1, -1};
        return;
    }
    add_text(model, text, BS_LIBRARY_FAILED_SENTENCE);
    for (size_t i = 0; i < w->reasons.count; i++)
        add_text(model, text, w->reasons.items[i]);
    add_text(model, text, BS_LIBRARY_RETRY_SENTENCE);
    int buttons = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    add_text(model, buttons, "Try again");
    add_text(model, buttons, "Quit");
    model->focus = (bs_focus){buttons, w->focus};
}

/* The mouse (ticket 23): one of the two buttons of the failed variant (the
 * core checked the index; CS-14). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    wait_state *w = screen->state;
    if (kind != BS_SECTION_BUTTONS || !w->reasons.count)
        return false;
    w->focus = item;
    return true;
}

const bs_screen_ops bs_screen_library_wait = {
    .name = "library_wait",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .build_model = build_model,
    .on_focus = on_focus,
    .no_rail = true,
};
