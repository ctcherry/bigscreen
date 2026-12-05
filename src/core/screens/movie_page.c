/*
 * The Movie page (visual reference A-movie-detail), opened by Select on a
 * Movie poster with the Movie's outside id as params. The information area
 * carries the Movie's details and art; one row of buttons:
 *
 *   no Resume Point:  [Play]                              [Mark watched]
 *   Resume Point:     [Resume from 1:12:40] [Play from start] [Mark watched]
 *
 * The information area also carries the file's Media Facts
 * (core/media_facts.h): badges and a details line, loaded with the Movie.
 *
 * The first is the primary action and holds focus when the page opens;
 * "Mark unwatched" replaces "Mark watched" on a Watched Movie. Play and
 * Resume reach bs_core_play (the Playback Controller, core/playback.h).
 *
 * If the Movie leaves the Library while the page is open, the page stays
 * with what it last showed and a disabled "No longer in the Library" in
 * place of its buttons (wayfinder 18). Back is the core's: pop one level.
 */
#include <stdlib.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/screens/screen.h"
#include "core/screens/title_model.h"
#include "core/timefmt.h"
#include "core/util.h"

typedef enum button {
    BTN_PLAY,       /* "Play", or "Resume from …" with a Resume Point */
    BTN_FROM_START, /* "Play from start", only with a Resume Point */
    BTN_MARK,       /* "Mark watched" / "Mark unwatched" */
} button;

typedef struct page_state {
    char *key;
    bool gone; /* no longer in the Library */
    bs_library_movie movie;
    bs_library_movie_details details;
    bs_media_facts media; /* Media Facts, loaded with the Movie */
    button buttons[3];
    int count;
    int focus;
} page_state;

static void load(bs_core *core, page_state *p)
{
    bs_library_movie movie;
    bs_library_movie_details details;
    if (bs_library_movie_get(bs_core_library_db(core), p->key, &movie, &details)) {
        bs_library_movie_free(&p->movie);
        bs_library_movie_details_clear(&p->details);
        p->movie = movie;
        p->details = details;
        p->gone = false;
        bs_media_facts_clear(&p->media);
        bs_library_movie_media(bs_core_library_db(core), p->key, &p->media);
    } else {
        p->gone = true; /* keep showing what was last known */
    }
    /* The buttons keep their place in the row, so focus stays on the same
     * kind of button when the set changes (e.g. a mark clears the Resume
     * Point: focus on Mark stays on Mark). */
    button old = p->count ? p->buttons[p->focus] : BTN_PLAY;
    p->count = 0;
    if (p->gone)
        return;
    p->buttons[p->count++] = BTN_PLAY;
    if (p->movie.watch.resume_ms > 0)
        p->buttons[p->count++] = BTN_FROM_START;
    p->buttons[p->count++] = BTN_MARK;
    p->focus = 0;
    for (int i = 0; i < p->count; i++)
        if (p->buttons[i] == old)
            p->focus = i;
}

static void enter(bs_core *core, bs_screen *screen, const void *params)
{
    page_state *p = bs_xcalloc(1, sizeof *p);
    p->key = bs_xstrdup(params);
    p->details.rating = -1;
    load(core, p);
    p->focus = 0; /* Play / Resume */
    screen->state = p;
}

static void leave(bs_core *core, bs_screen *screen)
{
    page_state *p = screen->state;
    free(p->key);
    bs_library_movie_free(&p->movie);
    bs_library_movie_details_clear(&p->details);
    bs_media_facts_clear(&p->media);
    free(p);
    screen->state = NULL;
}

static void on_data_changed(bs_core *core, bs_screen *screen) { load(core, screen->state); }

static bool on_action(bs_core *core, bs_screen *screen, const bs_action_event *event)
{
    page_state *p = screen->state;
    switch (event->action) {
    case BS_ACTION_LEFT:
        if (p->focus <= 0)
            return false;
        p->focus--;
        return true;
    case BS_ACTION_RIGHT:
        if (p->focus + 1 >= p->count)
            return false;
        p->focus++;
        return true;
    case BS_ACTION_SELECT: {
        if (!p->count)
            return false;
        bs_subject subject = {.kind = BS_SUBJECT_MOVIE, .key = p->key};
        switch (p->buttons[p->focus]) {
        case BTN_PLAY:
            bs_core_play(core, &subject, false);
            break;
        case BTN_FROM_START:
            bs_core_play(core, &subject, true);
            break;
        case BTN_MARK:
            bs_core_mark_watched(core, p->key, !p->movie.watch.watched);
            break;
        }
        return true;
    }
    default:
        return false;
    }
}

static void build_stack_entry(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const page_state *p = screen->state;
    bs_model_push_screen(model, BS_SCREEN_movie_page, BS_SUBJECT_MOVIE, p->key);
}

static void build_model(const bs_core *core, const bs_screen *screen, bs_screen_model *model)
{
    const page_state *p = screen->state;
    const bs_library_movie *m = &p->movie;
    bs_title_facts facts = bs_title_facts_of_movie(m, &p->details);
    facts.key = p->key; /* the Movie struct is empty when the page opened on a Movie that had left */
    bs_model_info *info = bs_title_info(model, &facts);
    bs_title_info_set_media(info, &p->media);

    /* The Unplayable reason line above the buttons (ticket 21). */
    if (!p->gone)
        bs_library_unplayable(bs_core_library_db(core), BS_SUBJECT_MOVIE, p->key, &info->unplayable);
    int section = bs_model_add_section(model, BS_SECTION_BUTTONS, NULL, 0);
    if (p->gone) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        bs_model_item_set_line(item, 0, "No longer in the Library");
        item->disabled = true;
        return; /* nothing to focus */
    }
    for (int i = 0; i < p->count; i++) {
        bs_model_item *item = bs_model_add_item(model, section, BS_CARD_TEXT, BS_SUBJECT_NONE, NULL);
        switch (p->buttons[i]) {
        case BTN_PLAY:
            item->primary = true;
            if (m->watch.resume_ms > 0) {
                char at[32];
                bs_format_position(m->watch.resume_ms, at, sizeof at);
                bs_model_item_set_line(item, 0, "Resume from %s", at);
                item->progress = bs_watch_progress(&m->watch, m->runtime_min);
            } else {
                bs_model_item_set_line(item, 0, "Play");
            }
            break;
        case BTN_FROM_START:
            bs_model_item_set_line(item, 0, "Play from start");
            break;
        case BTN_MARK:
            bs_model_item_set_line(item, 0, "%s", m->watch.watched ? "Mark unwatched" : "Mark watched");
            break;
        }
    }
    model->focus = (bs_focus){section, p->focus};
}

/* The mouse (ticket 23): a button (the core checked the index). */
static bool on_focus(bs_core *core, bs_screen *screen, bs_section_kind kind, int section, int item)
{
    (void)core;
    (void)section;
    if (kind != BS_SECTION_BUTTONS)
        return false;
    ((page_state *)screen->state)->focus = item;
    return true;
}

const bs_screen_ops bs_screen_movie_page = {
    .name = "movie_page",
    .enter = enter,
    .leave = leave,
    .on_action = on_action,
    .on_data_changed = on_data_changed,
    .reloads_on = BS_CHANGE_WATCH | BS_CHANGE_TITLES,
    .build_stack_entry = build_stack_entry,
    .build_model = build_model,
    .on_focus = on_focus,
};
