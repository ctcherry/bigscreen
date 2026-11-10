/*
 * Where bigscreen keeps things, from the XDG base-directory variables (so a
 * Flatpak's own directories just work):
 *
 *   config   $XDG_CONFIG_HOME/bigscreen/config.toml   (~/.config)
 *   cache    $XDG_CACHE_HOME/bigscreen/   catalog.db, artwork (~/.cache)
 *   data     $XDG_DATA_HOME/bigscreen/    state.db (~/.local/share)
 *   state    $XDG_STATE_HOME/bigscreen/   bigscreen.log (~/.local/state)
 */
#ifndef BS_PATHS_H
#define BS_PATHS_H

#include <stdbool.h>

#include "core/util.h"

typedef struct bs_dirs {
    char *cache;
    char *data;
    char *state;
} bs_dirs;

typedef struct bs_paths {
    char *home;        /* for showing paths as ~/...; may be NULL */
    char *flatpak_id;  /* $FLATPAK_ID when sandboxed, else NULL */
    char *config_file;
    bs_dirs dirs;
    char *log_file;
} bs_paths;

/* `lookup` is getenv or a test stand-in. Relative XDG values are ignored,
 * as the spec says. False when neither XDG_* nor HOME give a location. */
bool bs_paths_from_env(const char *(*lookup)(const char *name), bs_paths *out);
void bs_paths_free(bs_paths *paths);

/* "~/.config/bigscreen/config.toml" for paths under home; a copy otherwise.
 * In a Flatpak (FLATPAK_ID set) the bind-mounted
 * ~/.var/app/<id>/{config,cache,data}/bigscreen show under their host names
 * (~/.config/bigscreen, ~/.cache/bigscreen, ~/.local/share/bigscreen): same
 * directory, the one the admin edits (ADR 0006). Under the windows style,
 * with backslashes (bs_path_display). */
char *bs_paths_display(const bs_paths *paths, bs_path_style style, const char *path);

char *bs_dirs_catalog_db(const bs_dirs *dirs);
char *bs_dirs_state_db(const bs_dirs *dirs);

#endif
