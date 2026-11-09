/*
 * Screens are registered, not switched on. Each screen of the App Core
 * (Home, Movies grid, Series page, Error page, ...) lives in its own file,
 * src/core/screens/<name>.c, and defines one `const bs_screen_ops
 * bs_screen_<name>`. Adding a screen is: write that file, add one
 * BS_SCREEN(<name>) line to screen_list.h, and add the file to
 * src/core/meson.build. The core dispatches through bs_screen_table[].
 *
 * The renderer and the data-driven Menu entries are meant to follow the
 * same one-file-per-entry, table-registered pattern.
 */
#ifndef BS_SCREEN_H
#define BS_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

typedef struct bs_core bs_core;

/* One entry on the screen stack: its kind plus per-screen state. */
typedef struct bs_screen {
    int kind;    /* bs_screen_kind */
    void *state; /* owned by the screen's ops */
} bs_screen;

/* Forward declarations for the types later tickets introduce. */
typedef struct bs_action_event bs_action_event;
typedef struct bs_screen_model bs_screen_model;

typedef struct bs_screen_ops {
    const char *name;
    /* Called when pushed; allocates screen->state from params. */
    void (*enter)(bs_core *core, bs_screen *screen, const void *params);
    void (*leave)(bs_core *core, bs_screen *screen);
    /* Returns true if the screen consumed the Action. */
    bool (*on_action)(bs_core *core, bs_screen *screen, const bs_action_event *action);
    /* Called when the catalog or state changed underneath the screen. */
    void (*on_data_changed)(bs_core *core, bs_screen *screen);
    /* Fills the screen's part of the read-only Screen Model. */
    void (*build_model)(const bs_core *core, const bs_screen *screen, bs_screen_model *model);
} bs_screen_ops;

typedef enum bs_screen_kind {
#define BS_SCREEN(name) BS_SCREEN_##name,
#include "core/screens/screen_list.h"
#undef BS_SCREEN
    BS_SCREEN_KIND_COUNT
} bs_screen_kind;

/* Indexed by bs_screen_kind; NULL-terminated. */
extern const bs_screen_ops *const bs_screen_table[];

#endif
