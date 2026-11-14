/*
 * The keys overlay's content (Windows ticket 36): what each key does, read
 * from the Input Mapper's bindings now, so a [keys] remap shows as it is.
 * Pure: the core opens, closes and times the overlay (core.c); this builds
 * the model's part of it, and names keys the way a person reads them.
 *
 * Rows join the Actions that belong together ("Move" is the four
 * directions; in playback, "Back / forward 10 s" is seek_back/forward and
 * Left/Right, which seek there). A row lists keyboard keys; a remote's keys
 * ("AC Back", kernel codes) show only on a row that has no keyboard key.
 */
#ifndef BS_CORE_HELP_H
#define BS_CORE_HELP_H

#include "core/input_mapper.h"
#include "core/screen_model.h"

/* What the screen beneath is, for the current group and the note. */
typedef enum bs_help_context {
    BS_HELP_IN_BROWSE,     /* Home, grids, pages, Notices, the Menu */
    BS_HELP_IN_TEXT,       /* Search, where text is typed */
    BS_HELP_IN_PLAYBACK,   /* the playback screen */
    BS_HELP_IN_ERROR_PAGE, /* the Error page, "Getting your library…" */
} bs_help_context;

/* Fills `out` (cleared first with bs_model_help_free) and sets it active,
 * with the build line (core/build_info.h) as its `version`. */
void bs_help_build(const bs_input_mapper *mapper, bs_help_context context, bs_model_help *out);

/* A key as the overlay shows it: "Return" -> "Enter", "Up" -> "↑",
 * "PageUp" -> "Page Up", "Left Shift" -> "Shift", "AC Back" -> "Remote
 * Back", "scancode:358" -> "Remote Info". Free it. */
char *bs_help_key_label(const char *name);
/* Whether a key is a remote's rather than a keyboard's. */
bool bs_help_key_is_remote(const char *name);

#endif
