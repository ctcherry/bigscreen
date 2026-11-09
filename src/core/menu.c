#include "core/menu.h"

#include "core/core_internal.h"
#include "core/library.h"

static bs_watch_state watch_of(const bs_core *core, const bs_subject *s)
{
    return bs_library_watch_state(bs_core_library_db(core), s->key);
}

static bool is_unwatched(const bs_core *core, const bs_subject *s) { return !watch_of(core, s).watched; }
static bool is_watched(const bs_core *core, const bs_subject *s) { return watch_of(core, s).watched; }
static bool has_resume_point(const bs_core *core, const bs_subject *s) { return watch_of(core, s).resume_ms > 0; }

static void mark_watched(bs_core *core, const bs_subject *s) { bs_core_mark_watched(core, s->key, true); }
static void mark_unwatched(bs_core *core, const bs_subject *s) { bs_core_mark_watched(core, s->key, false); }
static void play_from_start(bs_core *core, const bs_subject *s) { bs_core_play(core, s, true); }

/* Later tickets append rows: Episodes, Seasons and Series for the marks,
 * Go to Series, Follow / Ignore / Back to automatic, Refresh catalog, the
 * sort/filter hint, Dismiss. */
static const bs_menu_entry table[] = {
    {"Mark watched", BS_MENU_ON(BS_SUBJECT_MOVIE), is_unwatched, mark_watched},
    {"Mark unwatched", BS_MENU_ON(BS_SUBJECT_MOVIE), is_watched, mark_unwatched},
    {"Play from start", BS_MENU_ON(BS_SUBJECT_MOVIE), has_resume_point, play_from_start},
};

size_t bs_menu_entries_for(const bs_core *core, const bs_subject *subject, const bs_menu_entry **out, size_t max)
{
    size_t n = 0;
    if (!subject || subject->kind == BS_SUBJECT_NONE || !subject->key)
        return 0;
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        const bs_menu_entry *e = &table[i];
        if (!(e->subjects & BS_MENU_ON(subject->kind)) || (e->applies && !e->applies(core, subject)))
            continue;
        if (n < max)
            out[n] = e;
        n++;
    }
    return n;
}
