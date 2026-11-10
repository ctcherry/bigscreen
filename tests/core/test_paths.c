/*
 * Folders (bs_paths_from_env, ADR 0012): per host flavour, the environment
 * comes first; unset, empty and relative values say nothing; then the
 * lookup's fallback. Driven by a table standing in for the environment and
 * one standing in for the OS.
 */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/paths.h"
#include "core/util.h"

typedef struct fake_env {
    const char *const *vars;     /* "NAME", "value", ..., NULL */
    const char *const *fallback; /* the same, for the OS's answers; may be NULL */
    int fallback_calls;
} fake_env;

static const char *find(const char *const *table, const char *name)
{
    for (size_t i = 0; table && table[i]; i += 2)
        if (strcmp(table[i], name) == 0)
            return table[i + 1];
    return NULL;
}

static const char *fake_get(void *ctx, const char *name) { return find(((fake_env *)ctx)->vars, name); }

static char *fake_fallback(void *ctx, const char *name)
{
    fake_env *env = ctx;
    env->fallback_calls++;
    const char *value = find(env->fallback, name);
    return value ? bs_xstrdup(value) : NULL;
}

static bool from(bs_host_flavour host, fake_env *env, const char *account, bs_paths *out)
{
    bs_env_lookup lookup = {.ctx = env, .env = fake_get, .fallback = env->fallback ? fake_fallback : NULL};
    return bs_paths_from_env(host, &lookup, account, out);
}

/* --- Linux --- */

static void test_linux_xdg_variables_come_first(void)
{
    const char *vars[] = {"HOME", "/home/ann", "XDG_CONFIG_HOME", "/x/config", "XDG_CACHE_HOME", "/x/cache",
                          "XDG_DATA_HOME", "/x/data", "XDG_STATE_HOME", "/x/state", NULL};
    fake_env env = {.vars = vars};
    bs_paths p;
    CHECK(from(BS_HOST_LINUX, &env, "ann", &p));
    CHECK_STR(p.home, "/home/ann");
    CHECK_STR(p.config_file, "/x/config/bigscreen/config.toml");
    CHECK_STR(p.dirs.cache, "/x/cache/bigscreen");
    CHECK_STR(p.dirs.data, "/x/data/bigscreen");
    CHECK_STR(p.dirs.state, "/x/state/bigscreen");
    CHECK_STR(p.log_file, "/x/state/bigscreen/bigscreen.log");
    CHECK_STR(p.account, "ann");
    CHECK(p.flatpak_id == NULL);
    bs_paths_free(&p);
}

static void test_linux_empty_and_relative_xdg_fall_back_to_home(void)
{
    const char *vars[] = {"HOME", "/home/ann", "XDG_CONFIG_HOME", "", "XDG_CACHE_HOME", "cache",
                          "XDG_DATA_HOME", "./data", NULL};
    fake_env env = {.vars = vars};
    bs_paths p;
    CHECK(from(BS_HOST_LINUX, &env, NULL, &p));
    CHECK_STR(p.config_file, "/home/ann/.config/bigscreen/config.toml");
    CHECK_STR(p.dirs.cache, "/home/ann/.cache/bigscreen");
    CHECK_STR(p.dirs.data, "/home/ann/.local/share/bigscreen");
    CHECK_STR(p.dirs.state, "/home/ann/.local/state/bigscreen");
    CHECK_STR(p.log_file, "/home/ann/.local/state/bigscreen/bigscreen.log");
    CHECK(p.account == NULL);
    bs_paths_free(&p);
}

static void test_linux_flatpak_id_is_kept(void)
{
    const char *vars[] = {"HOME", "/home/ann", "FLATPAK_ID", "dev.bigscreen.App", "XDG_CONFIG_HOME",
                          "/home/ann/.var/app/dev.bigscreen.App/config", NULL};
    fake_env env = {.vars = vars};
    bs_paths p;
    CHECK(from(BS_HOST_LINUX, &env, NULL, &p));
    CHECK_STR(p.flatpak_id, "dev.bigscreen.App");
    CHECK_STR(p.config_file, "/home/ann/.var/app/dev.bigscreen.App/config/bigscreen/config.toml");
    bs_paths_free(&p);

    const char *empty[] = {"HOME", "/home/ann", "FLATPAK_ID", "", NULL};
    env.vars = empty;
    CHECK(from(BS_HOST_LINUX, &env, NULL, &p));
    CHECK(p.flatpak_id == NULL);
    bs_paths_free(&p);
}

static void test_linux_without_home_or_xdg_fails(void)
{
    const char *relative_home[] = {"HOME", "ann", NULL};
    fake_env env = {.vars = relative_home};
    bs_paths p;
    CHECK(!from(BS_HOST_LINUX, &env, "ann", &p));
    CHECK(p.config_file == NULL && p.account == NULL);

    const char *xdg_only[] = {"XDG_CONFIG_HOME", "/c", "XDG_CACHE_HOME", "/k", "XDG_DATA_HOME", "/d",
                              "XDG_STATE_HOME", "/s", NULL};
    env.vars = xdg_only;
    CHECK(from(BS_HOST_LINUX, &env, NULL, &p));
    CHECK(p.home == NULL);
    CHECK_STR(p.config_file, "/c/bigscreen/config.toml");
    bs_paths_free(&p);
}

static void test_linux_fallback_answers_home_only_when_the_environment_doesnt(void)
{
    const char *os[] = {"HOME", "/home/pw", NULL};
    const char *set[] = {"HOME", "/home/ann", NULL};
    fake_env env = {.vars = set, .fallback = os};
    bs_paths p;
    CHECK(from(BS_HOST_LINUX, &env, NULL, &p));
    CHECK_STR(p.home, "/home/ann");
    CHECK_INT(env.fallback_calls, 0);
    bs_paths_free(&p);

    const char *empty[] = {"HOME", "", NULL};
    env.vars = empty;
    CHECK(from(BS_HOST_LINUX, &env, NULL, &p));
    CHECK_STR(p.home, "/home/pw");
    CHECK_STR(p.config_file, "/home/pw/.config/bigscreen/config.toml");
    bs_paths_free(&p);
}

/* --- Windows --- */

static const char *const win_os[] = {"USERPROFILE", "C:\\Users\\os",
                                     "APPDATA", "C:\\Users\\os\\AppData\\Roaming",
                                     "LOCALAPPDATA", "C:\\Users\\os\\AppData\\Local", NULL};

static void test_windows_environment_comes_first(void)
{
    const char *vars[] = {"USERPROFILE", "C:\\Users\\ann", "APPDATA", "C:\\Users\\ann\\AppData\\Roaming",
                          "LOCALAPPDATA", "C:\\Users\\ann\\AppData\\Local",
                          "HOME", "/home/ignored", "XDG_CONFIG_HOME", "/ignored", "FLATPAK_ID", "ignored", NULL};
    fake_env env = {.vars = vars, .fallback = win_os};
    bs_paths p;
    CHECK(from(BS_HOST_WINDOWS, &env, "PC\\ann", &p));
    CHECK_STR(p.home, "C:/Users/ann");
    CHECK_STR(p.config_file, "C:/Users/ann/AppData/Roaming/bigscreen/config.toml");
    CHECK_STR(p.dirs.data, "C:/Users/ann/AppData/Local/bigscreen");
    CHECK_STR(p.dirs.state, "C:/Users/ann/AppData/Local/bigscreen");
    CHECK_STR(p.dirs.cache, "C:/Users/ann/AppData/Local/bigscreen/cache");
    CHECK_STR(p.log_file, "C:/Users/ann/AppData/Local/bigscreen/bigscreen.log");
    CHECK_STR(p.account, "PC\\ann");
    CHECK(p.flatpak_id == NULL);
    CHECK_INT(env.fallback_calls, 0);
    bs_paths_free(&p);
}

static void test_windows_unset_empty_and_relative_use_the_fallback(void)
{
    /* USERPROFILE unset, APPDATA empty, LOCALAPPDATA relative (rootless and
     * drive-relative both count). */
    const char *vars[] = {"APPDATA", "", "LOCALAPPDATA", "\\Users\\ann\\AppData\\Local", NULL};
    fake_env env = {.vars = vars, .fallback = win_os};
    bs_paths p;
    CHECK(from(BS_HOST_WINDOWS, &env, NULL, &p));
    CHECK_INT(env.fallback_calls, 3);
    CHECK_STR(p.home, "C:/Users/os");
    CHECK_STR(p.config_file, "C:/Users/os/AppData/Roaming/bigscreen/config.toml");
    CHECK_STR(p.dirs.cache, "C:/Users/os/AppData/Local/bigscreen/cache");
    bs_paths_free(&p);

    const char *drive_relative[] = {"USERPROFILE", "C:Users\\ann", "APPDATA", "D:\\Roam",
                                    "LOCALAPPDATA", "AppData\\Local", NULL};
    env = (fake_env){.vars = drive_relative, .fallback = win_os};
    CHECK(from(BS_HOST_WINDOWS, &env, NULL, &p));
    CHECK_INT(env.fallback_calls, 2);
    CHECK_STR(p.home, "C:/Users/os");
    CHECK_STR(p.config_file, "D:/Roam/bigscreen/config.toml");
    CHECK_STR(p.dirs.data, "C:/Users/os/AppData/Local/bigscreen");
    bs_paths_free(&p);
}

static void test_windows_unc_and_trailing_separators(void)
{
    const char *vars[] = {"USERPROFILE", "\\\\nas\\home\\ann\\", "APPDATA", "\\\\nas\\home\\ann\\Roaming\\",
                          "LOCALAPPDATA", "E:\\", NULL};
    fake_env env = {.vars = vars};
    bs_paths p;
    CHECK(from(BS_HOST_WINDOWS, &env, NULL, &p));
    CHECK_STR(p.config_file, "//nas/home/ann/Roaming/bigscreen/config.toml");
    CHECK_STR(p.dirs.data, "E:/bigscreen");
    CHECK_STR(p.dirs.cache, "E:/bigscreen/cache");
    bs_paths_free(&p);
}

static void test_windows_fails_without_appdata_or_localappdata(void)
{
    const char *no_local[] = {"USERPROFILE", "C:\\Users\\ann", "APPDATA", "C:\\Users\\ann\\AppData\\Roaming",
                              NULL};
    fake_env env = {.vars = no_local};
    bs_paths p;
    CHECK(!from(BS_HOST_WINDOWS, &env, "PC\\ann", &p));
    CHECK(p.config_file == NULL && p.home == NULL && p.account == NULL);

    /* A relative fallback answer counts for nothing either. */
    const char *bad_os[] = {"APPDATA", "Roaming", "LOCALAPPDATA", "C:\\L", NULL};
    const char *none[] = {NULL};
    env = (fake_env){.vars = none, .fallback = bad_os};
    CHECK(!from(BS_HOST_WINDOWS, &env, NULL, &p));

    /* No USERPROFILE anywhere is fine: home only shortens shown paths. */
    const char *no_home[] = {"APPDATA", "C:\\R", "LOCALAPPDATA", "C:\\L", NULL};
    env = (fake_env){.vars = no_home};
    CHECK(from(BS_HOST_WINDOWS, &env, NULL, &p));
    CHECK(p.home == NULL);
    CHECK_STR(p.dirs.state, "C:/L/bigscreen");
    bs_paths_free(&p);
}

int main(void)
{
    RUN(test_linux_xdg_variables_come_first);
    RUN(test_linux_empty_and_relative_xdg_fall_back_to_home);
    RUN(test_linux_flatpak_id_is_kept);
    RUN(test_linux_without_home_or_xdg_fails);
    RUN(test_linux_fallback_answers_home_only_when_the_environment_doesnt);
    RUN(test_windows_environment_comes_first);
    RUN(test_windows_unset_empty_and_relative_use_the_fallback);
    RUN(test_windows_unc_and_trailing_separators);
    RUN(test_windows_fails_without_appdata_or_localappdata);
    return test_report();
}
