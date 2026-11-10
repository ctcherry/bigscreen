/*
 * Where bigscreen keeps things. On every OS the folders come from the
 * environment first, and the OS is only asked when the environment says
 * nothing (ADR 0012). A variable that is unset, empty or relative says
 * nothing.
 *
 * Linux, from the XDG base-directory variables (so a Flatpak's own
 * directories just work):
 *
 *   config   $XDG_CONFIG_HOME/bigscreen/config.toml   (~/.config)
 *   cache    $XDG_CACHE_HOME/bigscreen/   catalog.db, artwork (~/.cache)
 *   data     $XDG_DATA_HOME/bigscreen/    state.db (~/.local/share)
 *   state    $XDG_STATE_HOME/bigscreen/   bigscreen.log (~/.local/state)
 *
 * Windows, with the known folders as the fallback:
 *
 *   home     %USERPROFILE%
 *   config   %APPDATA%\bigscreen\config.toml
 *   data     %LOCALAPPDATA%\bigscreen\        state.db
 *   state    %LOCALAPPDATA%\bigscreen\        bigscreen.log
 *   cache    %LOCALAPPDATA%\bigscreen\cache\  catalog.db, artwork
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
    char *account;     /* the platform's account name, for the permission
                        * remedy (DOMAIN\user on Windows); may be NULL */
    char *config_file;
    bs_dirs dirs;
    char *log_file;
} bs_paths;

/* Which OS's folder rules to follow. */
typedef enum bs_host_flavour {
    BS_HOST_LINUX,   /* XDG_*_HOME, then HOME */
    BS_HOST_WINDOWS, /* APPDATA, LOCALAPPDATA, USERPROFILE */
    /* macOS (later, not built): config, data and state in
     * $HOME/Library/Application Support/bigscreen, cache in
     * $HOME/Library/Caches/bigscreen, HOME falling back to getpwuid. */
} bs_host_flavour;

/* How the core asks about the environment, injected so it stays pure. */
typedef struct bs_env_lookup {
    void *ctx;
    /* The variable's value, or NULL when unset (getenv, or a test table). */
    const char *(*env)(void *ctx, const char *name);
    /* The OS's answer for a variable the environment said nothing about
     * (Windows: the known folder behind APPDATA, LOCALAPPDATA or
     * USERPROFILE), in the host's spelling, or NULL. The core frees it. May
     * itself be NULL: no fallback. */
    char *(*fallback)(void *ctx, const char *name);
} bs_env_lookup;

/* Fills `out` by `host`'s rules, every path in the core's '/' form. A
 * fallback answer that is relative is ignored too. `account` is copied (may
 * be NULL). False when the environment and fallback leave a folder unknown:
 * Linux, neither XDG_* nor HOME; Windows, APPDATA or LOCALAPPDATA. */
bool bs_paths_from_env(bs_host_flavour host, const bs_env_lookup *lookup, const char *account,
                       bs_paths *out);
void bs_paths_free(bs_paths *paths);

/* "~/.config/bigscreen/config.toml" for paths under home; a copy otherwise.
 * In a Flatpak (FLATPAK_ID set) the bind-mounted
 * ~/.var/app/<id>/{config,cache,data}/bigscreen show under their host names
 * (~/.config/bigscreen, ~/.cache/bigscreen, ~/.local/share/bigscreen): same
 * directory, the one the admin edits (ADR 0006). Under the windows style,
 * the whole path with backslashes (bs_path_display), never "~\": cmd
 * doesn't know "~", and Windows users don't write it. */
char *bs_paths_display(const bs_paths *paths, bs_path_style style, const char *path);

char *bs_dirs_catalog_db(const bs_dirs *dirs);
char *bs_dirs_state_db(const bs_dirs *dirs);

#endif
