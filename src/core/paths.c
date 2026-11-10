#include "core/paths.h"

#include <stdlib.h>
#include <string.h>

#include "core/util.h"

static char *base_dir(const char *(*lookup)(const char *), const char *var, const char *home,
                      const char *fallback)
{
    const char *value = lookup(var);
    if (value && value[0] == '/')
        return bs_path_join(BS_PATH_POSIX, value, "bigscreen");
    if (!home)
        return NULL;
    char *base = bs_path_join(BS_PATH_POSIX, home, fallback);
    char *dir = bs_path_join(BS_PATH_POSIX, base, "bigscreen");
    free(base);
    return dir;
}

bool bs_paths_from_env(const char *(*lookup)(const char *name), bs_paths *out)
{
    *out = (bs_paths){0};
    const char *home = lookup("HOME");
    if (home && home[0] != '/')
        home = NULL;
    out->home = home ? bs_xstrdup(home) : NULL;
    const char *flatpak_id = lookup("FLATPAK_ID");
    out->flatpak_id = flatpak_id && flatpak_id[0] ? bs_xstrdup(flatpak_id) : NULL;
    char *config_dir = base_dir(lookup, "XDG_CONFIG_HOME", home, ".config");
    out->dirs.cache = base_dir(lookup, "XDG_CACHE_HOME", home, ".cache");
    out->dirs.data = base_dir(lookup, "XDG_DATA_HOME", home, ".local/share");
    out->dirs.state = base_dir(lookup, "XDG_STATE_HOME", home, ".local/state");
    if (config_dir)
        out->config_file = bs_path_join(BS_PATH_POSIX, config_dir, "config.toml");
    if (out->dirs.state)
        out->log_file = bs_path_join(BS_PATH_POSIX, out->dirs.state, "bigscreen.log");
    free(config_dir);
    if (!out->config_file || !out->dirs.cache || !out->dirs.data || !out->dirs.state) {
        bs_paths_free(out);
        return false;
    }
    return true;
}

void bs_paths_free(bs_paths *paths)
{
    free(paths->home);
    free(paths->flatpak_id);
    free(paths->config_file);
    free(paths->dirs.cache);
    free(paths->dirs.data);
    free(paths->dirs.state);
    free(paths->log_file);
    *paths = (bs_paths){0};
}

/* Inside the Flatpak, ~/.var/app/<id>/<kind>/bigscreen is the host's
 * <host>/bigscreen bind-mounted. Returns the host spelling of `path`, or
 * NULL if `path` isn't under one of them. */
static char *host_name_of_sandbox_path(const bs_paths *paths, size_t home_len, const char *path)
{
    static const struct {
        const char *kind, *host;
    } mounts[] = {{"config", ".config"}, {"cache", ".cache"}, {"data", ".local/share"}};
    for (size_t i = 0; i < sizeof mounts / sizeof mounts[0]; i++) {
        char *prefix = bs_xasprintf("%.*s/.var/app/%s/%s/bigscreen", (int)home_len, paths->home,
                                    paths->flatpak_id, mounts[i].kind);
        size_t n = strlen(prefix);
        bool under = strncmp(path, prefix, n) == 0 && (path[n] == '/' || path[n] == '\0');
        free(prefix);
        if (under)
            return bs_xasprintf("~/%s/bigscreen%s", mounts[i].host, path + n);
    }
    return NULL;
}

static char *home_relative(const bs_paths *paths, const char *path)
{
    if (paths->home) {
        size_t n = strlen(paths->home);
        while (n > 1 && paths->home[n - 1] == '/')
            n--;
        if (strncmp(path, paths->home, n) == 0 && path[n] == '/') {
            if (paths->flatpak_id) {
                char *host = host_name_of_sandbox_path(paths, n, path);
                if (host)
                    return host;
            }
            return bs_xasprintf("~%s", path + n);
        }
    }
    return bs_xstrdup(path);
}

char *bs_paths_display(const bs_paths *paths, bs_path_style style, const char *path)
{
    char *internal = home_relative(paths, path);
    char *shown = bs_path_display(style, internal);
    free(internal);
    return shown;
}

/* The XDG rules above are POSIX ones, so their joins use the posix style;
 * a join below a folder that isn't a bare root reads the same in both. */
char *bs_dirs_catalog_db(const bs_dirs *dirs) { return bs_path_join(BS_PATH_POSIX, dirs->cache, "catalog.db"); }
char *bs_dirs_state_db(const bs_dirs *dirs) { return bs_path_join(BS_PATH_POSIX, dirs->data, "state.db"); }
