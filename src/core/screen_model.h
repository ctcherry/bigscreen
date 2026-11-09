/*
 * The Screen Model: everything the renderer draws and the tests check, as
 * plain data (spec, "Screen Model shape"). The core owns it and rebuilds it
 * from its screens when something changed; bs_core_model() hands out a
 * read-only pointer that stays valid until the next call into the core.
 *
 * Shape:
 *   screens[]   the screen stack, bottom first; the last entry is on top.
 *   sections[]  the visible content of the top screen: rows, grids,
 *               Episode lists, keyboards, button sets. Each holds items
 *               (cards, buttons, rows of text).
 *   focus       the focused item as a (section, item) path; -1/-1 = none.
 *   next_deadline_ms  when the core next needs bs_core_tick (Clock
 *               monotonic ms), or -1.
 *   revision    changes whenever the model was rebuilt, so a reader can
 *               tell "same as last time" without comparing contents.
 *
 * Still to come, appended here by their tickets: the information area
 * (focused Title's details and fanart), Notices (toast and list) and
 * playback state.
 *
 * Screens fill the model in their build_model op with the builder
 * functions at the bottom; nothing else writes it.
 */
#ifndef BS_SCREEN_MODEL_H
#define BS_SCREEN_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/screens/screen_kind.h"
#include "core/util.h"

/* What an item is about, as the outside world identifies it. The key is
 * the same outside id the State Store uses: "tmdb:603" or "imdb:tt0133093"
 * for a Movie (later "tvdb:81189" for a Series, and so on). */
typedef enum bs_subject_kind {
    BS_SUBJECT_NONE,
    BS_SUBJECT_MOVIE,
    BS_SUBJECT_SERIES,
    BS_SUBJECT_EPISODE,
} bs_subject_kind;

typedef struct bs_subject {
    bs_subject_kind kind;
    char *key; /* NULL for BS_SUBJECT_NONE */
} bs_subject;

typedef enum bs_card_kind {
    BS_CARD_POSTER,    /* portrait poster: grids, Recently Added Movies */
    BS_CARD_LANDSCAPE, /* fanart + clearlogo: Continue Watching, Next Up, ... */
    BS_CARD_MISSING,   /* Next Up Episode that has aired without a file */
    BS_CARD_TEXT,      /* buttons, Episode rows, Menu entries */
} bs_card_kind;

/* Image roles. A handle is an opaque string the Artwork Pipeline resolves
 * (core/artwork.h); it changes whenever the image does. NULL = no such
 * image: a Movie's poster is never NULL (a generated title card stands in),
 * and with no fanart the renderer uses the poster handle's blurred backdrop
 * variant. Until a handle's art is on the GPU the card shows its title
 * placeholder. */
typedef enum bs_image_role {
    BS_IMAGE_POSTER,
    BS_IMAGE_FANART,
    BS_IMAGE_CLEARLOGO,
    BS_IMAGE_ROLE_COUNT
} bs_image_role;

#define BS_MODEL_MAX_LINES 3

typedef struct bs_model_item {
    bs_subject subject;
    bs_card_kind card;
    char *lines[BS_MODEL_MAX_LINES]; /* label lines, top first; NULL = none */
    double progress;                 /* Resume Point fraction 0..1; 0 = no bar */
    bool watched;                    /* Watched tick */
    bool unplayable;                 /* can't-play mark */
    char *badge;                     /* e.g. "+3 more"; NULL = none */
    bool disabled;                   /* dimmed, can't be chosen */
    char *images[BS_IMAGE_ROLE_COUNT];
} bs_model_item;

typedef enum bs_section_kind {
    BS_SECTION_GRID,
    BS_SECTION_ROW,
    BS_SECTION_EPISODE_LIST,
    BS_SECTION_KEYBOARD,
    BS_SECTION_BUTTONS,
} bs_section_kind;

typedef struct bs_model_section {
    bs_section_kind kind;
    char *title;    /* "Movies", "Continue Watching", ...; may be NULL */
    int columns;    /* grids: items per row; 0 otherwise */
    char *empty_text; /* the one-sentence empty state shown when there are no items; may be NULL */
    bs_model_item *items;
    size_t item_count;
    size_t item_cap;
} bs_model_section;

typedef struct bs_model_screen {
    bs_screen_kind kind;
    bs_subject subject; /* e.g. the Movie a Movie page is for */
} bs_model_screen;

typedef struct bs_focus {
    int section; /* index into sections, or -1 */
    int item;    /* index into that section's items, or -1 */
} bs_focus;

/* The rail: chrome across sections, not a screen (its state lives in the
 * core). Entries are fixed; `current` is the section whose root screen is
 * showing, `focus_entry` the entry the cursor is on while the rail has focus
 * (-1 otherwise). The rail expands exactly while focused. */
typedef enum bs_rail_section {
    BS_RAIL_HOME,
    BS_RAIL_MOVIES,
    BS_RAIL_SERIES,
    BS_RAIL_SEARCH,
    BS_RAIL_ENTRY_COUNT
} bs_rail_section;

typedef struct bs_model_rail {
    const char *labels[BS_RAIL_ENTRY_COUNT]; /* "Home", "Movies", ...; static strings */
    int current;                             /* a bs_rail_section */
    bool focused;
    int focus_entry;
    bool expanded;
} bs_model_rail;

typedef struct bs_screen_model {
    bs_model_screen *screens;
    size_t screen_count;
    size_t screen_cap;
    bs_model_section *sections;
    size_t section_count;
    size_t section_cap;
    bs_focus focus;
    int64_t next_deadline_ms;
    /* Bumped by the core each time it rebuilds the model; the renderer
     * redraws only when it moves. */
    uint64_t revision;
    /* Appended by ticket 07. */
    bs_model_rail rail;
    /* Set when the Household confirmed "Exit bigscreen?"; the loop quits. */
    bool quit_requested;
} bs_screen_model;

/* ---- Reading ------------------------------------------------------------ */

/* The top of the stack, or NULL when empty. */
const bs_model_screen *bs_model_top(const bs_screen_model *model);
/* The first section of that kind, or NULL. */
const bs_model_section *bs_model_find_section(const bs_screen_model *model, bs_section_kind kind);
/* The focused item, or NULL. */
const bs_model_item *bs_model_focused(const bs_screen_model *model);

/* ---- Building (screens only) ------------------------------------------- */

void bs_model_clear(bs_screen_model *model);
void bs_model_push_screen(bs_screen_model *model, bs_screen_kind kind, bs_subject_kind subject_kind,
                          const char *subject_key);
/* Returns the new section's index. */
int bs_model_add_section(bs_screen_model *model, bs_section_kind kind, const char *title, int columns);
/* Sets the sentence shown when the section has no items. */
void bs_model_section_set_empty_text(bs_screen_model *model, int section, const char *text);
/* Adds a blank item to a section; the pointer is valid until the next add. */
bs_model_item *bs_model_add_item(bs_screen_model *model, int section, bs_card_kind card,
                                 bs_subject_kind subject_kind, const char *subject_key);
void bs_model_item_set_line(bs_model_item *item, int line, const char *fmt, ...) BS_PRINTF(3, 4);
void bs_model_item_set_image(bs_model_item *item, bs_image_role role, const char *handle);

#endif
