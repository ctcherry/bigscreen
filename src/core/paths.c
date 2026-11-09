#include "core/paths.h"

#include <stdlib.h>
#include <string.h>

#include "core/util.h"

static char *base_dir(const char *(*lookup)(const char *), const char *var, const char *home,
                      const char *fallback)
{
    const char *value = lookup(var);
    if (value && value[0] == '/')
        return bs_path_join(value, "bigscreen");
    if (!home)
        return NULL;
    char *base = bs_path_join(home, fallback);
    char *dir = bs_path_join(base, "bigscreen");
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
    char *config_dir = base_dir(lookup, "XDG_CONFIG_HOME", home, ".config");
    out->dirs.cache = base_dir(lookup, "XDG_CACHE_HOME", home, ".cache");
    out->dirs.data = base_dir(lookup, "XDG_DATA_HOME", home, ".local/share");
    out->dirs.state = base_dir(lookup, "XDG_STATE_HOME", home, ".local/state");
    if (config_dir)
        out->config_file = bs_path_join(config_dir, "config.toml");
    if (out->dirs.state)
        out->log_file = bs_path_join(out->dirs.state, "bigscreen.log");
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
    free(paths->config_file);
    free(paths->dirs.cache);
    free(paths->dirs.data);
    free(paths->dirs.state);
    free(paths->log_file);
    *paths = (bs_paths){0};
}

char *bs_paths_display(const bs_paths *paths, const char *path)
{
    if (paths->home) {
        size_t n = strlen(paths->home);
        while (n > 1 && paths->home[n - 1] == '/')
            n--;
        if (strncmp(path, paths->home, n) == 0 && path[n] == '/')
            return bs_xasprintf("~%s", path + n);
    }
    return bs_xstrdup(path);
}

char *bs_dirs_catalog_db(const bs_dirs *dirs) { return bs_path_join(dirs->cache, "catalog.db"); }
char *bs_dirs_state_db(const bs_dirs *dirs) { return bs_path_join(dirs->data, "state.db"); }
