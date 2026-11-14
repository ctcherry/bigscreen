/*
 * The Menu overlay: the entries core/menu.h offers for one subject, as a
 * vertical list of text buttons under the subject's title. Up/Down move
 * (never wrapping), Select closes the overlay and then runs the entry, and
 * Back (or Menu again) closes it. Either way focus is back on the item the
 * Menu was opened from, because the screen beneath kept its own focus.
 */
#include <stdlib.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/menu.h"
#include "core/screens/screen.h"
#include "core/util.h"

typedef struct menu_state {
    bs_subject subject;
    char *title;
    const bs_menu_entry *entries[BS_MENU_MAX_ENTRIES];
    size_t count;
    int focus;
} menu_state;

/* Focus stays on the same command across a reload (Codex R2S1): a sync can
 * add or drop rows above it ("Mark Series watched" appears once something
 * is unwatched), and OK must not then run another command. The table's
 * entries are static, so the pointer names the command. Gone: the same
 * index, clamped.
 *
 * An Episode's fallback key ("tvdb:100:s01e01") moves to its tvdb key in
 * the sync that gives it a tvdbId (the carry-over), and that sync reloads
 * the Menu (TITLES): the subject follows, as playback's keys do (ticket
 * 189), so the entries and what they mark use the key the Watch State is
 * under now (Codex R3C-1). */
static void load(const bs_core *core, menu_state *m)
{
    if (m->subject.kind == BS_SUBJECT_EPISODE && m->subject.key) {
        char *now = bs_library_episode_key_now(bs_core_library_db(core), m->subject.key);
        if (now) {
            free(m->subject.key);
            m->subject.key = now;
        }
    }
    const bs_menu_entry *focused =
        m->focus >= 0 && (size_t)m->focus < m->count ? m->entries[m->focus] : NULL;
    size_t n = bs_menu_entries_for(core, &m->subject, m->entries, BS_MENU_MAX_ENTRIES);
    m->count = n < BS_MENU_MAX_ENTRIES ? n : BS_MENU_MAX_ENTRIES;
    for (size_t i = 0; focused && i < m->count; i++)
        if (m->entries[i] == focused)
            m->focus = (int)i;
    if (m->focus >= (int)m->count)
        m->focus = (int)m->count - 1;
    if (m->focus < 0)
        m->focus = 0;
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    const bs_menu_params *p = params;
    menu_state *m = bs_xcalloc(1, sizeof *m);
    m->subject = (bs_subject){.kind = p->subject.kind, .key = p->subject.key ? bs_xstrdup(p->subject.key) : NULL};
    m->title = p->title ? bs_xstrdup(p->title) : NULL;
    load(core, m);
    screen->state = m;
}

static void leave(bs_core *core, bs_screen *screen)
{
    menu_state *m = screen->state;
    free(m->subject.key);
    free(m->title);
    free(m);
    screen->state = NULL;
}

static void on_data_changed(bs_core *core, bs_screen *screen) { load(core, screen->state); }

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    menu_state *m = screen->state;
    switch (event->action) {
    case BS_ACTION_UP:
        if (m->focus > 0)
            m->focus--;
        return true;
    case BS_ACTION_DOWN:
        if (m->focus + 1 < (int)m->count)
            m->focus++;
        return true;
    case BS_ACTION_LEFT:
    case BS_ACTION_RIGHT:
        return true; /* nothing beside it; the page under it doesn't move */
    case BS_ACTION_BACK:
    case BS_ACTION_MENU:
        bs_core_pop_screen(core);
        return true;
    case BS_ACTION_SELECT: {
        if (m->focus < 0 || (size_t)m->focus >= m->count) {
            bs_core_pop_screen(core);
            return true;
        }
        /* Close first (that frees this state), then run the entry. */
        const bs_menu_entry *entry = m->entries[m->focus];
        bs_subject subject = {.kind = m->subject.kind, .key = m->subject.key};
        m->subject.key = NULL;
        bs_core_pop_screen(core);
        entry->run(core, &subject);
        free(subject.key);
        return true;
    }
    default:
        return true; /* the Menu is modal */
    }
}

static void build_stack_entry(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const menu_state *m = screen->state;
    bs_model_push_screen(model, BS_SCREEN_menu, m->subject.kind, m->subject.key);
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const menu_state *m = screen->state;
    if (m->title)
        bs_model_set_overlay_title(model, "%s", m->title);
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    for (size_t i = 0; i < m->count; i++) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "%s", m->entries[i]->label);
    }
    model->focus = m->count ? (bs_focus){section, m->focus} : (bs_focus){-1, -1};
}

/* The mouse (ticket 23): a button (the core checked the index). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    if (kind != BS_SECTION_BUTTONS)
        return false;
    ((menu_state *)screen->state)->focus = item;
    return true;
}

const bs_screen_ops bs_screen_menu = {
    .name = "menu",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .reloads_on = BS_CHANGE_WATCH | BS_CHANGE_TITLES,
    .build_stack_entry = build_stack_entry,
    .build_model = build_model,
    .overlay = true,
    .on_focus = on_focus,
};
