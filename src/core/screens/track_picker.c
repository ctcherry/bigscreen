/*
 * The track picker (ticket 13): an overlay over the playback screen, opened
 * by the Playback Overlay's Audio and Subtitles buttons (one section) and
 * by Menu (both). Each section lists "Auto (…)" first (ticket 50: what the
 * rules choose; picking it forgets the remembered pick), "Off"
 * (subtitles), the preferred languages, then "More languages…", which
 * expands in place to the rest (core/track_rules.h builds the entries and
 * their labels). The selected entry is Auto while the kind follows the
 * rules, else the playing track, with the badge "Chosen" when it is the
 * remembered pick. Up/Down move through the sections without
 * wrapping; OK plays that track, remembers it (language + kind, in
 * state.db; Auto forgets it) and closes; Back or Menu closes without a change. Playback
 * carries on beneath it.
 */
#include <stdlib.h>

#include "core/core_internal.h"
#include "core/playback.h"
#include "core/screens/screen.h"
#include "core/util.h"

typedef struct picker_state {
    unsigned sections;
    bool expanded[2]; /* audio, subtitles */
    int section;      /* the focused row: index among the shown sections */
    int item;
} picker_state;

static const bool section_audio[2] = {true, false};

/* The shown sections, as indexes into section_audio. */
static int shown(const picker_state *s, int out[2])
{
    int n = 0;
    if (s->sections & BS_PICKER_AUDIO)
        out[n++] = 0;
    if (s->sections & BS_PICKER_SUBTITLES)
        out[n++] = 1;
    return n;
}

static void menu_of(const bs_core *core, const picker_state *s, int which, bs_track_menu *menu)
{
    bs_playback_track_menu(core, bs_core_playback(core), section_audio[which], s->expanded[which], menu);
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    picker_state *s = bs_xcalloc(1, sizeof *s);
    const bs_track_picker_params *p = params;
    s->sections = p->sections;
    /* Focus starts on what is playing in the first section. */
    int which[2];
    if (shown(s, which)) {
        bs_track_menu menu;
        menu_of(core, s, which[0], &menu);
        for (size_t i = 0; i < menu.count; i++)
            if (menu.entries[i].selected)
                s->item = (int)i;
        bs_track_menu_free(&menu);
    }
    screen->state = s;
}

static void leave(bs_core *core, bs_screen *screen)
{
    free(screen->state);
    screen->state = NULL;
}

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    picker_state *s = screen->state;
    if (event->phase != BS_ACTION_PRESS)
        return true;
    int which[2] = {0, 0};
    int n = shown(s, which);
    bs_track_menu menu;
    /* The track list can shrink under an open picker: the focus is then
     * shown on the last entry (build_model), so it acts from there too. */
    menu_of(core, s, which[s->section], &menu);
    if (menu.count && s->item >= (int)menu.count)
        s->item = (int)menu.count - 1;
    bs_track_menu_free(&menu);
    switch (event->action) {
    case BS_ACTION_UP:
        if (s->item > 0) {
            s->item--;
        } else if (s->section > 0) {
            s->section--;
            menu_of(core, s, which[s->section], &menu);
            s->item = (int)menu.count - 1;
            bs_track_menu_free(&menu);
        }
        return true;
    case BS_ACTION_DOWN:
        menu_of(core, s, which[s->section], &menu);
        if (s->item + 1 < (int)menu.count) {
            s->item++;
        } else if (s->section + 1 < n) {
            s->section++;
            s->item = 0;
        }
        bs_track_menu_free(&menu);
        return true;
    case BS_ACTION_BACK:
    case BS_ACTION_MENU:
        bs_core_pop_screen(core);
        return true;
    case BS_ACTION_SELECT: {
        menu_of(core, s, which[s->section], &menu);
        if (s->item < 0 || (size_t)s->item >= menu.count) {
            bs_track_menu_free(&menu);
            bs_core_pop_screen(core);
            return true;
        }
        const bs_track_entry *entry = &menu.entries[s->item];
        if (entry->more) {
            s->expanded[which[s->section]] = true; /* the rest take its place; focus stays */
            bs_track_menu_free(&menu);
            return true;
        }
        bs_playback_pick_track(core, bs_core_playback(core), section_audio[which[s->section]], entry);
        bs_track_menu_free(&menu);
        bs_core_pop_screen(core);
        return true;
    }
    default:
        return true; /* modal; Left and Right have nowhere to go */
    }
}

static void build_stack_entry(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    bs_model_push_screen(model, BS_SCREEN_track_picker, BS_SUBJECT_NONE, NULL);
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const picker_state *s = screen->state;
    int which[2] = {0, 0};
    int n = shown(s, which);
    /* n counts the sections asked for (1 or 2); a file with no tracks gives
     * empty menus, not n == 0. */
    bs_model_set_overlay_title(model, "%s",
                               n != 1 ? "Audio and subtitles" : which[0] == 0 ? "Audio" : "Subtitles");
    bs_focus focus = {-1, -1};
    for (int k = 0; k < n; k++) {
        bs_track_menu menu;
        menu_of(core, s, which[k], &menu);
        int section = bs_model_add_section(model, BS_SECTION_BUTTONS,
                                           n == 2 ? (which[k] == 0 ? "Audio" : "Subtitles") : NULL, 0);
        for (size_t i = 0; i < menu.count; i++) {
            bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
            bs_model_item_set_line(item, 0, "%s", menu.entries[i].label);
            item->selected = menu.entries[i].selected;
            if (menu.entries[i].chosen)
                item->badge = bs_xstrdup("Chosen"); /* a remembered pick, told apart from Auto (ticket 50) */
        }
        if (k == s->section)
            focus = (bs_focus){section, menu.count ? (s->item < (int)menu.count ? s->item : (int)menu.count - 1) : -1};
        bs_track_menu_free(&menu);
    }
    model->focus = focus;
}

/* The mouse (ticket 23): an entry of either list (sections are built in
 * the order shown). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    picker_state *s = screen->state;
    int which[2];
    if (kind != BS_SECTION_BUTTONS || section >= shown(s, which))
        return false;
    s->section = section;
    s->item = item;
    return true;
}

const bs_screen_ops bs_screen_track_picker = {
    .name = "track_picker",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .build_stack_entry = build_stack_entry,
    .build_model = build_model,
    .overlay = true,
    .on_focus = on_focus,
};
