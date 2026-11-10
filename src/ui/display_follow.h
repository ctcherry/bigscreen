/*
 * Where the window is while the Display is lost (spec item 14, ticket 18):
 * the loop follows the OS and never moves the window back itself.
 *
 *   - While the core counts the Display gone (the model's display_gone),
 *     the window counts as hidden: nothing is drawn.
 *   - It draws again when the Display is back (the OS's display added, then
 *     the core's back after the drain), or when, after a display was
 *     removed, the OS has put the window on a display that is still there
 *     (SDL's WINDOW_DISPLAY_CHANGED).
 *   - A display added forgets that placement: the Display may be the one
 *     back, and a later move is told again.
 *
 * Pure, so tests/ui/ runs it on every OS; loop.c feeds it SDL's events.
 */
#ifndef BS_UI_DISPLAY_FOLLOW_H
#define BS_UI_DISPLAY_FOLLOW_H

#include <stdbool.h>

typedef struct bs_display_follow {
    bool removal_seen; /* a display went since the last one came */
    bool placed_live;  /* since then, the OS put the window on a live display */
} bs_display_follow;

/* SDL_EVENT_DISPLAY_REMOVED. */
void bs_display_follow_removed(bs_display_follow *f);
/* SDL_EVENT_DISPLAY_ADDED. */
void bs_display_follow_added(bs_display_follow *f);
/* SDL_EVENT_WINDOW_DISPLAY_CHANGED: `live` when the window's display is
 * one SDL still lists. */
void bs_display_follow_moved(bs_display_follow *f, bool live);
/* Whether the window counts as hidden, given the model's display_gone. */
bool bs_display_follow_hidden(const bs_display_follow *f, bool display_gone);

#endif
