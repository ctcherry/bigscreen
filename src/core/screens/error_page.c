/* The Error page; see error_page.h. */
#include "core/screens/error_page.h"

#include <stdlib.h>

#include "core/core_internal.h"
#include "core/screens/screen.h"
#include "core/util.h"

enum { BTN_TRY_AGAIN, BTN_QUIT };

typedef struct error_state {
    char **sentences;
    size_t count;
    int focus;
} error_state;

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    const bs_error_page_params *p = params;
    error_state *e = bs_xcalloc(1, sizeof *e);
    if (p && p->report) {
        for (size_t i = 0; i < p->report->count; i++) {
            if (p->report->items[i].status != BS_CHECK_FAIL)
                continue;
            e->sentences = bs_xrealloc(e->sentences, (e->count + 1) * sizeof *e->sentences);
            e->sentences[e->count++] = bs_xstrdup(p->report->items[i].message);
        }
    }
    if (!e->count) {
        e->sentences = bs_xcalloc(1, sizeof *e->sentences);
        e->sentences[e->count++] = bs_xstrdup("bigscreen can't start. Check its log, then choose Try again.");
    }
    screen->state = e;
}

static void leave(bs_core *core, bs_screen *screen)
{
    error_state *e = screen->state;
    for (size_t i = 0; i < e->count; i++)
        free(e->sentences[i]);
    free(e->sentences);
    free(e);
    screen->state = NULL;
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    error_state *e = screen->state;
    switch (event->action) {
    case BS_ACTION_LEFT:
    case BS_ACTION_UP:
        e->focus = BTN_TRY_AGAIN;
        break;
    case BS_ACTION_RIGHT:
    case BS_ACTION_DOWN:
        e->focus = BTN_QUIT;
        break;
    case BS_ACTION_SELECT:
        if (e->focus == BTN_TRY_AGAIN)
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

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const error_state *e = screen->state;
    int text = bs_model_add_section(model, BS_SECTION_ROW, NULL, 0);
    for (size_t i = 0; i < e->count; i++) {
        bs_model_item *item = bs_model_add_item(model, text, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%s", e->sentences[i]);
    }
    int buttons = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    static const char *const names[] = {"Try again", "Quit"};
    for (int i = 0; i < 2; i++) {
        bs_model_item *item = bs_model_add_item(model, buttons, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%s", names[i]);
    }
    model->focus = (bs_focus){buttons, e->focus};
}

/* The mouse (ticket 23): a button (the core checked the index). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    if (kind != BS_SECTION_BUTTONS)
        return false;
    ((error_state *)screen->state)->focus = item;
    return true;
}

const bs_screen_ops bs_screen_error_page = {
    .name = "error_page",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .build_model = build_model,
    .on_focus = on_focus,
    .no_rail = true,
};
