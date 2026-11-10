/* Where the window is while the Display is lost; see display_follow.h. */
#include "ui/display_follow.h"

void bs_display_follow_removed(bs_display_follow *f) { f->removal_seen = true; }

void bs_display_follow_added(bs_display_follow *f) { *f = (bs_display_follow){0}; }

void bs_display_follow_moved(bs_display_follow *f, bool live) { f->placed_live = f->removal_seen && live; }

bool bs_display_follow_hidden(const bs_display_follow *f, bool display_gone) { return display_gone && !f->placed_live; }
