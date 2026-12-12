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
 *   content_screen  the index in screens[] whose sections are shown: the
 *               topmost screen that isn't an overlay.
 *   overlay     an overlay screen on top (the Menu, Exit confirm): its own
 *               sections, focus and title, drawn over the content screen
 *               dimmed. While one is up the content focus is -1/-1.
 *   info        the information area: the Title a page (or Home's
 *               focused card) is about, with its details and image handles.
 *
 * Screens fill the model in their build_model op with the builder
 * functions at the bottom; nothing else writes it.
 */
#ifndef BS_SCREEN_MODEL_H
#define BS_SCREEN_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/rgb.h"
#include "core/screens/screen_kind.h"
#include "core/util.h"

/* What an item is about, as the outside world identifies it. The key is
 * the same outside id the State Store uses: "tmdb:603" or "imdb:tt0133093"
 * for a Movie ("tvdb:81189" for a Series). */
typedef enum bs_subject_kind {
    BS_SUBJECT_NONE,
    BS_SUBJECT_MOVIE,
    BS_SUBJECT_SERIES,
    BS_SUBJECT_EPISODE,
    BS_SUBJECT_NOTICE, /* appended by ticket 20: a Notice on the Notices page; key = the Notice's key */
    BS_SUBJECT_SEASON, /* appended by ticket 16: a Season tab on the Series page; key = "<series key>:season:<n>" */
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
#define BS_MODEL_MEDIA_BADGES 3 /* bs_model_info.media_badges */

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
    /* Appended by ticket 06: the primary action (Play / Resume / "Play
     * S2·E5"), drawn filled amber even when not focused. */
    bool primary;
    /* Appended by ticket 08. `selected`: the chosen tab of a TABS section
     * (the Season whose Episodes are listed), whether or not it has focus.
     * `runtime_min`: an Episode row's runtime (0 = unknown). */
    bool selected;
    int runtime_min;
    /* Appended by batch 12 (D-stalls, US-1): how many cells the item takes in
     * a KEYBOARD section (0 or 1 = one). A KEYBOARD's items flow left to right
     * and top to bottom in a grid of the section's `columns` cells; a row ends
     * when its cells are used, so a painter needs no key index or count.
     * Search's Space, Delete and Clear take 2. 0 elsewhere.
     * Also by batch 12, a new use of `selected`: in Search's results GRID
     * exactly one item is selected while there are results, the one the
     * information area describes and that focus is on or returns to, whether
     * focus is on the keyboard or in the results. None with no results. */
    int span;
    /* Appended by Media Facts: an Episode row's file at a glance, "4K ·
     * HDR10 · Atmos" (core/media_facts.h); NULL = nothing known. */
    char *media;
} bs_model_item;

typedef enum bs_section_kind {
    BS_SECTION_GRID,
    BS_SECTION_ROW,
    BS_SECTION_EPISODE_LIST,
    BS_SECTION_KEYBOARD,
    BS_SECTION_BUTTONS,
    /* Appended by ticket 08: a row of tabs (the Series page's Seasons);
     * one item is `selected`. */
    BS_SECTION_TABS,
    /* Appended by ticket 19: a grid's letter strip (one text item per slot,
     * '#' then A–Z; `disabled` = no Titles under that letter, `selected` =
     * the focused poster's letter), and its sort/filter header (a BUTTONS
     * section: "Sort" and "Unwatched only"; `selected` = the filter is on). */
    BS_SECTION_LETTER_STRIP,
} bs_section_kind;

typedef struct bs_model_section {
    bs_section_kind kind;
    char *title;    /* "Movies", "Continue Watching", ...; may be NULL */
    int columns;    /* grids: items per row; 0 otherwise */
    char *empty_text; /* the one-sentence empty state shown when there are no items; may be NULL */
    bs_model_item *items;
    size_t item_count;
    size_t item_cap;
    char *empty_hint; /* appended by ticket 19: a second, smaller line under empty_text; may be NULL */
    /* Appended by batch 12 (D-stalls, US-13): which row this is, stable
     * whichever other rows show and whatever the heading says. Home: the
     * row's bs_home_row_kind, 0 .. BS_MODEL_HOME_ROW_IDS - 1 (Continue
     * Watching, Next Up, Recently Added Episodes, Recently Added Movies).
     * 0 elsewhere. */
    int row_id;
} bs_model_section;

/* How many row_id values Home uses, so a painter can size its arrays
 * without home_rules.h (home.c asserts it equals BS_HOME_ROW_COUNT). */
#define BS_MODEL_HOME_ROW_IDS 4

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
    /* Appended by batch 12 (D-stalls): the content screen has a rail, true on
     * every screen but playback, the Error page and "Getting your library…"
     * (bs_core_rail_present). The rail is drawn and takes clicks only then. */
    bool present;
} bs_model_rail;

/* An overlay screen's part of the model. The overlay's own builder calls
 * (bs_model_add_section, focus, bs_model_set_overlay_title) land here
 * instead of in the content's sections; see bs_core_model. */
typedef struct bs_model_overlay {
    bool active;
    bs_screen_kind kind;
    char *title; /* e.g. the Title a Menu is for, or "Exit bigscreen?"; may be NULL */
    bs_model_section *sections;
    size_t section_count;
    size_t section_cap;
    bs_focus focus;
} bs_model_overlay;

/* The information area: what a page (Movie page, Series page and
 * Home's focused card) is about. Numbers use 0 / negative for unknown.
 * The backdrop is the fanart handle's backdrop variant, else the poster
 * handle's (the blurred fallback), with the poster card standing in,
 * blurred and darkened, until that is made (ui/backdrop.h); it covers the
 * whole window. The clearlogo is drawn over it, or the
 * title as styled text when there's none. */
typedef struct bs_model_info {
    bool present;
    bs_subject subject;
    char *title;
    int year;            /* 0 = unknown */
    int runtime_min;     /* 0 = unknown */
    double rating;       /* 0..10; < 0 = none */
    char *certification; /* "PG-13"; NULL = none */
    char *overview;      /* full text; NULL = none */
    char *images[BS_IMAGE_ROLE_COUNT];
    /* Appended by ticket 08, for a Series: regular Seasons (0 = not a
     * Series), and the Follow State tag ("Following" / "Ignored"; NULL when
     * Automatic). */
    int season_count;
    char *tag;
    /* Appended by ticket 21: the Unplayable reason line, quiet, above the
     * page's buttons ("This file looks damaged."); NULL = none. */
    char *unplayable;
    /* Appended by Media Facts (core/media_facts.h): the file as measured.
     * The Movie page's are its Movie's; the Series page's describe
     * `episode`. Badges "4K", "HDR10", "TrueHD Atmos 7.1" (NULL after the
     * last); `media` the quieter details line; NULL = nothing known. */
    char *media_badges[BS_MODEL_MEDIA_BADGES];
    char *media;
    /* Also by Media Facts, the Series page only: the Episode its panel
     * describes (the focused row's, or the main button's when focus is
     * on it); present = false while focus is on the tabs. `heading` is
     * "S2·E5 · The Long Night", `meta` "Sep 24, 2026 · 54 min" or
     * "Missing", `overview` the Episode's (NULL = none). */
    struct {
        bool present;
        char *heading;
        char *meta;
        char *overview;
    } episode;
} bs_model_info;

/* Playback (appended by ticket 09): what the playback screen shows. It is
 * a screen, not an overlay, pushed over the page Play was pressed on; the
 * video is drawn beneath the UI while `video` is set. */
typedef enum bs_playback_phase {
    BS_PLAYBACK_OFF,      /* no playback screen is the content screen */
    BS_PLAYBACK_STARTING, /* loading, paused, until the first frame is ready */
    BS_PLAYBACK_PLAYING,
    BS_PLAYBACK_PAUSED,
    BS_PLAYBACK_MESSAGE,  /* it couldn't start: `message` until Back or OK */
    /* Appended by ticket 10: loaded and paused while the display switches
     * and the TV/AVR re-locks; the hold screen shows, audio and video start
     * together when it ends. */
    BS_PLAYBACK_HOLD,
    /* Appended by ticket 14: an Episode ended and Auto-play stopped on a
     * screen over the Series' dimmed fanart (`end` says which). The Player
     * holds nothing; `video` is off. */
    BS_PLAYBACK_END,
} bs_playback_phase;

/* Which stop screen BS_PLAYBACK_END shows (ticket 14). The screen's
 * sections hold one BUTTONS section with the focused, primary "Play
 * S3·E1" / "Play S2·E8" for SEASON and STILL_WATCHING; MISSING and
 * UNPLAYABLE have no button (OK and Back return to the page). */
typedef enum bs_playback_end {
    BS_PLAYBACK_END_NONE,
    BS_PLAYBACK_END_SEASON,         /* "End of Season 2" + "Play S3·E1" */
    BS_PLAYBACK_END_MISSING,        /* "S2·E6 missing" */
    BS_PLAYBACK_END_UNPLAYABLE,     /* "S2·E6 can't be played" (ticket 21 decides which) */
    BS_PLAYBACK_END_STILL_WATCHING, /* "Still watching?" + "Play S2·E8" */
} bs_playback_end;

/* One row of the Info Panel. */
typedef struct bs_model_stat_row {
    char *label;
    char *value;
} bs_model_stat_row;

typedef struct bs_model_playback {
    bs_playback_phase phase;
    bool video;          /* draw the Player's picture under the UI */
    bs_subject subject;  /* the Movie (later Episode) playing */
    char *title;
    int64_t position_ms; /* whole seconds; -1 = unknown */
    int64_t duration_ms; /* -1 = unknown */
    char *message;       /* one sentence, MESSAGE only */
    /* Appended by ticket 12: the Playback Overlay (PLAYING / PAUSED only).
     * While `overlay` is set the screen's sections hold its BUTTONS
     * section (Play/Pause primary, Audio, Subtitles, Next Episode for
     * Episodes) and model->focus is on one of them, unless the progress
     * bar has focus (`bar_focused`, focus -1/-1). */
    bool overlay;
    bool bar_focused;
    /* Holding a seek key: the preview marker the release will seek to. */
    bool scrubbing;
    int64_t preview_ms;      /* -1 = no preview */
    /* The overlay is hidden but the mini progress bar shows (after a seek,
     * or while scrubbing). */
    bool mini_bar;
    /* Burn-in: paused 5 min, the overlay hidden and the picture drawn at
     * ~30% (BS_BURN_IN_DIM_OPACITY). */
    bool dimmed;
    int64_t ends_at_wall_ms; /* Clock wall ms the file ends at this rate; -1 = unknown */
    int64_t *chapter_ms;     /* chapter starts, ascending (ticks on the bar) */
    size_t chapter_count;
    /* Appended by ticket 14. `title` is "S2·E5 · Title" for an Episode
     * (subject kind EPISODE). The Next Episode prompt (PLAYING / PAUSED):
     * `prompt_label` "Next episode · S2·E6 · Title" and the countdown's
     * whole seconds left (frozen while paused; without a credits chapter,
     * the file's time left, ticket 48). END: which stop screen and
     * its heading. */
    bool prompt;
    char *prompt_label;
    int countdown_s;
    bs_playback_end end;
    char *end_title;
    /* Appended by ticket 21. MESSAGE: `heading` ("Couldn't play Dune",
     * "Playback stopped") over the reason sentence (`message`) and a
     * quieter `detail` (the path, the --check --files hint, mpv's message;
     * NULL = none). `waiting`: the Media Share is slow to answer, "Waiting
     * for the Media Share…" shows (on the hold screen while STARTING, with
     * a spinner over the last frame while PLAYING). */
    char *heading;
    char *detail;
    bool waiting;
    /* Appended by Windows ticket 48: the prompt's countdown in whole
     * seconds when it came (10 at a credits chapter; with none, what was
     * left of the file), so the bar runs down from full. */
    int countdown_total_s;
    /* Appended by the Info Panel (core/info_rules.h; PLAYING / PAUSED,
     * not dimmed): it shows, with its rows, label and value ("Video",
     * "HEVC · 3840×2160 · 23.976 fps"); none until the Player's first
     * answer. */
    bool info_panel;
    bs_model_stat_row *info_rows;
    size_t info_row_count;
} bs_model_playback;

/* Notices (appended by ticket 20; core/notices.h). `items` are the active,
 * undismissed Notices, oldest first; the rail shows the "N notices" entry
 * (`label`) while there are any. `toast` is the sentence of the 8 s toast
 * while it shows, else NULL; it is never set while a playback session is
 * on. */
typedef struct bs_model_notice {
    char *key;
    char *sentence;
} bs_model_notice;

typedef struct bs_model_notices {
    bs_model_notice *items;
    size_t count;
    char *label; /* "1 notice", "3 notices"; NULL when there are none */
    char *toast; /* NULL = no toast showing */
} bs_model_notices;

/* The keys overlay (appended by Windows ticket 36; core/help.h): what
 * each key does, read from the Input Mapper, drawn over everything (the
 * rail, overlays and playback included) while `active`. Three groups,
 * navigation, playback and the app, in that order; `current` marks the one
 * about the screen that is up. Each row is a few Actions ("Move" is the
 * four directions) with the keys bound to them now, as short labels ("↑",
 * "Enter", "Page Up"), at most BS_HELP_MAX_KEYS (`more` counts the rest). */
#define BS_HELP_MAX_KEYS 5

typedef struct bs_model_help_row {
    char *label;
    char *keys[BS_HELP_MAX_KEYS];
    size_t key_count;
    size_t more;
} bs_model_help_row;

typedef enum bs_help_group {
    BS_HELP_NAVIGATION,
    BS_HELP_PLAYBACK,
    BS_HELP_APP,
    BS_HELP_GROUP_COUNT
} bs_help_group;

typedef struct bs_model_help_section {
    const char *title; /* static: "Navigation", "Playback", "bigscreen" */
    bool current;
    bs_model_help_row *rows;
    size_t row_count;
} bs_model_help_section;

typedef struct bs_model_help {
    bool active;
    char *title;  /* "Keyboard shortcuts" */
    char *note;   /* a line about the screen that is up (Search: what types); NULL = none */
    char *footer; /* how it closes: "Esc, ? or F1 closes this. It closes by itself after 30 s." */
    bs_model_help_section groups[BS_HELP_GROUP_COUNT];
    /* Appended by ticket 164: what this build is, exactly the line
     * `bigscreen --version` prints and the first log line starts with
     * ("bigscreen 0.1.0 (commit 5a3fe30, built 2026-11-13, debug)";
     * core/build_info.h), drawn small and dim in the overlay's bottom
     * corner. Static; never freed. */
    const char *version;
} bs_model_help;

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
    /* Appended by ticket 06. */
    int content_screen; /* index into screens, -1 = none */
    bs_model_overlay overlay;
    bs_model_info info;
    /* Appended by ticket 09. */
    bs_model_playback playback;
    /* Appended by ticket 20. */
    bs_model_notices notices;
    /* Set when Try again was chosen on the Error page; the loop then asks
     * the CLI to start over (bs_ui_options.restart) and swaps the core. */
    bool retry_requested;
    /* Appended by ticket 18: true while the content screen takes typed text
     * (Search, with no overlay up). The loop then asks SDL for text input and
     * hands it to bs_core_on_text; the key table stops mapping letters,
     * digits and Space to Actions. */
    bool wants_text;
    /* Appended by Windows ticket 17: the Display is lost (gone past its
     * grace). The window counts as hidden: the loop doesn't draw until it
     * is back. */
    bool display_gone;
    /* Appended by Windows ticket 34: how many toggle_fullscreen presses
     * the core has taken (never while wants_text). The loop toggles the
     * window each time it moves. */
    uint32_t fullscreen_toggles;
    /* Appended by Windows ticket 33: the accent colour (the config's
     * [ui] accent; BS_ACCENT_DEFAULT, the amber, without a config). The
     * renderer derives every accent shade from it. */
    bs_rgb accent;
    /* Appended by Windows ticket 36: the keys overlay. While it is active
     * wants_text is false (keys close it, nothing types underneath). */
    bs_model_help help;
    /* Appended by Windows ticket 47: focus last moved by the pointer (hover
     * or an edge zone), not by a key, the pad or the wheel. A card row then
     * slides only as far as brings the focused card wholly into view, so
     * hovering a card never slides the row from under the pointer. */
    bool focus_by_pointer;
} bs_screen_model;

/* ---- Reading ------------------------------------------------------------ */

/* The top of the stack, or NULL when empty. */
const bs_model_screen *bs_model_top(const bs_screen_model *model);
/* The first section of that kind, or NULL. */
const bs_model_section *bs_model_find_section(const bs_screen_model *model, bs_section_kind kind);
/* The focused item, or NULL. */
const bs_model_item *bs_model_focused(const bs_screen_model *model);
/* The screen whose sections are shown (under any overlay), or NULL. */
const bs_model_screen *bs_model_content(const bs_screen_model *model);
/* The overlay's first section of that kind / focused item, or NULL (also
 * when no overlay is up). */
const bs_model_section *bs_model_overlay_find_section(const bs_screen_model *model, bs_section_kind kind);
const bs_model_item *bs_model_overlay_focused(const bs_screen_model *model);

/* ---- Building (screens only) ------------------------------------------- */

void bs_model_clear(bs_screen_model *model);
void bs_model_push_screen(bs_screen_model *model, bs_screen_kind kind, bs_subject_kind subject_kind,
                          const char *subject_key);
/* Returns the new section's index. */
int bs_model_add_section(bs_screen_model *model, bs_section_kind kind, const char *title, int columns);
/* Sets the sentence shown when the section has no items. */
void bs_model_section_set_empty_text(bs_screen_model *model, int section, const char *text);
void bs_model_section_set_empty_hint(bs_screen_model *model, int section, const char *text);
/* Sets the section's stable row id (Home's rows; appended by batch 12). */
void bs_model_section_set_row_id(bs_screen_model *model, int section, int row_id);
/* Adds a blank item to a section; the pointer is valid until the next add. */
bs_model_item *bs_model_add_item(bs_screen_model *model, int section, bs_card_kind card,
                                 bs_subject_kind subject_kind, const char *subject_key);
void bs_model_item_set_line(bs_model_item *item, int line, const char *fmt, ...) BS_PRINTF(3, 4);
void bs_model_item_set_image(bs_model_item *item, bs_image_role role, const char *handle);
/* Overlay screens: the heading shown above the overlay's sections. */
void bs_model_set_overlay_title(bs_screen_model *model, const char *fmt, ...) BS_PRINTF(2, 3);
/* Starts the information area about a subject; fill the numbers directly
 * and the strings with the setters. */
bs_model_info *bs_model_set_info(bs_screen_model *model, bs_subject_kind kind, const char *key, const char *title);
void bs_model_info_set_text(char **field, const char *text); /* &info->overview, &info->certification */
void bs_model_info_set_image(bs_model_info *info, bs_image_role role, const char *handle);
/* Starts the playback part for the content screen (phase, subject, title);
 * fill the numbers directly and the message with bs_model_info_set_text. */
bs_model_playback *bs_model_set_playback(bs_screen_model *model, bs_playback_phase phase, bs_subject_kind kind,
                                         const char *key, const char *title);
/* For the core: adds a listed Notice (and keeps the rail label, "N
 * notices", in step), and sets or clears the toast. */
void bs_model_add_notice(bs_screen_model *model, const char *key, const char *sentence);
void bs_model_set_toast(bs_screen_model *model, const char *sentence);
/* For the core: moves `from`'s sections, focus and overlay title into
 * `to`'s overlay part (an overlay screen builds into a scratch model). */
void bs_model_take_overlay(bs_screen_model *to, bs_screen_model *from, bs_screen_kind kind);
/* Frees the keys overlay's part and zeroes it (inactive). */
void bs_model_help_free(bs_model_help *help);

#endif
