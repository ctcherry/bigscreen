#include "core/paths.h"

#include <stdlib.h>
#include <string.h>

#include "core/util.h"

static bs_path_style style_of(bs_host_flavour host)
{
    return host == BS_HOST_WINDOWS ? BS_PATH_WINDOWS : BS_PATH_POSIX;
}

/* `value` in the core's form if it's absolute under `host`'s style, else
 * NULL: empty and relative values say nothing. */
static char *absolute_or_null(bs_host_flavour host, const char *value)
{
    if (!value)
        return NULL;
    char *path = bs_path_internal(style_of(host), value);
    if (bs_path_is_absolute(style_of(host), path))
        return path;
    free(path);
    return NULL;
}

/* A folder variable: the environment first, then the lookup's fallback.
 * NULL when neither gives an absolute path. */
static char *folder_var(bs_host_flavour host, const bs_env_lookup *lookup, const char *name)
{
    char *path = absolute_or_null(host, lookup->env(lookup->ctx, name));
    if (path || !lookup->fallback)
        return path;
    char *answer = lookup->fallback(lookup->ctx, name);
    path = absolute_or_null(host, answer);
    free(answer);
    return path;
}

/* $<var>/bigscreen, or <home>/<fallback>/bigscreen (XDG). */
static char *xdg_dir(const bs_env_lookup *lookup, const char *var, const char *home, const char *fallback)
{
    char *value = absolute_or_null(BS_HOST_LINUX, lookup->env(lookup->ctx, var));
    if (value) {
        char *dir = bs_path_join(BS_PATH_POSIX, value, "bigscreen");
        free(value);
        return dir;
    }
    if (!home)
        return NULL;
    char *base = bs_path_join(BS_PATH_POSIX, home, fallback);
    char *dir = bs_path_join(BS_PATH_POSIX, base, "bigscreen");
    free(base);
    return dir;
}

static void linux_paths(const bs_env_lookup *lookup, bs_paths *out, char **config_dir)
{
    out->home = folder_var(BS_HOST_LINUX, lookup, "HOME");
    const char *flatpak_id = lookup->env(lookup->ctx, "FLATPAK_ID");
    out->flatpak_id = flatpak_id && flatpak_id[0] ? bs_xstrdup(flatpak_id) : NULL;
    *config_dir = xdg_dir(lookup, "XDG_CONFIG_HOME", out->home, ".config");
    out->dirs.cache = xdg_dir(lookup, "XDG_CACHE_HOME", out->home, ".cache");
    out->dirs.data = xdg_dir(lookup, "XDG_DATA_HOME", out->home, ".local/share");
    out->dirs.state = xdg_dir(lookup, "XDG_STATE_HOME", out->home, ".local/state");
}

static void windows_paths(const bs_env_lookup *lookup, bs_paths *out, char **config_dir)
{
    const bs_path_style W = BS_PATH_WINDOWS;
    out->home = folder_var(BS_HOST_WINDOWS, lookup, "USERPROFILE");
    char *roaming = folder_var(BS_HOST_WINDOWS, lookup, "APPDATA");
    char *local = folder_var(BS_HOST_WINDOWS, lookup, "LOCALAPPDATA");
    if (roaming)
        *config_dir = bs_path_join(W, roaming, "bigscreen");
    if (local) {
        out->dirs.data = bs_path_join(W, local, "bigscreen");
        out->dirs.state = bs_xstrdup(out->dirs.data);
        out->dirs.cache = bs_path_join(W, out->dirs.data, "cache");
    }
    free(roaming);
    free(local);
}

bool bs_paths_from_env(bs_host_flavour host, const bs_env_lookup *lookup, const char *account,
                       bs_paths *out)
{
    *out = (bs_paths){0};
    char *config_dir = NULL;
    if (host == BS_HOST_WINDOWS)
        windows_paths(lookup, out, &config_dir);
    else
        linux_paths(lookup, out, &config_dir);
    out->account = account ? bs_xstrdup(account) : NULL;
    bs_path_style style = style_of(host);
    if (config_dir)
        out->config_file = bs_path_join(style, config_dir, "config.toml");
    if (out->dirs.state)
        out->log_file = bs_path_join(style, out->dirs.state, "bigscreen.log");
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
    free(paths->account);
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
    /* Windows shows the whole path: cmd doesn't know "~", and Windows users
     * don't write it (the config still accepts "~\" as input, ADR 0012). */
    if (style == BS_PATH_WINDOWS)
        return bs_path_display(style, path);
    char *internal = home_relative(paths, path);
    char *shown = bs_path_display(style, internal);
    free(internal);
    return shown;
}

/* The XDG rules above are POSIX ones, so their joins use the posix style;
 * a join below a folder that isn't a bare root reads the same in both. */
char *bs_dirs_catalog_db(const bs_dirs *dirs) { return bs_path_join(BS_PATH_POSIX, dirs->cache, "catalog.db"); }
char *bs_dirs_state_db(const bs_dirs *dirs) { return bs_path_join(BS_PATH_POSIX, dirs->data, "state.db"); }
