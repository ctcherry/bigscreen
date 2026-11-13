/* Inside the Flatpak (Linux only): FLATPAK_ID set and the XDG dirs under
 * ~/.var/app/<id>/, shown by their host names. */
#include <stdlib.h>

#include "../test.h"
#include "cli_harness.h"

/* In the Flatpak the XDG dirs are ~/.var/app/<id>/..., with the host's
 * bigscreen dirs bind-mounted inside; paths show as the host names. */
static void test_flatpak_shows_host_names(void)
{
    cli_env *env = cli_env_new();
    char *app = bs_xasprintf("%s/.var/app/io.github.ctcherry.bigscreen", env->home);
    char *e1 = bs_xasprintf("XDG_CONFIG_HOME=%s/config", app);
    char *e2 = bs_xasprintf("XDG_CACHE_HOME=%s/cache", app);
    char *e3 = bs_xasprintf("XDG_DATA_HOME=%s/data", app);
    const char *sandboxed[] = {"FLATPAK_ID=io.github.ctcherry.bigscreen", e1, e2, e3, NULL};
    const char *plain[] = {e1, e2, e3, NULL};
    free(cli_env_write(env, "home/.var/app/io.github.ctcherry.bigscreen/config/bigscreen/config.toml",
                       "[sonarr]\nurl = \"http://127.0.0.1:9\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"
                       "[radarr]\nurl = \"http://127.0.0.1:9\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n",
                       0600));

    cli_result r = cli_proc_wait(cli_spawn(env, NULL, sandboxed, "--check", NULL));
    CHECK_CONTAINS(r.out, "The config file ~/.config/bigscreen/config.toml is valid.");
    CHECK_CONTAINS(r.out, "The cache folder ~/.cache/bigscreen is writable.");
    CHECK_CONTAINS(r.out, "The data folder ~/.local/share/bigscreen is writable.");
    CHECK_NOT_CONTAINS(r.out, ".var/app");
    /* The startup log line too (stderr), not just the check lines. */
    CHECK_CONTAINS(r.err, "config ~/.config/bigscreen/config.toml");
    CHECK_NOT_CONTAINS(r.err, ".var/app");
    cli_result_free(&r);

    /* Without FLATPAK_ID the same variables show as they are. */
    r = cli_proc_wait(cli_spawn(env, NULL, plain, "--check", NULL));
    CHECK_CONTAINS(r.out, "~/.var/app/io.github.ctcherry.bigscreen/cache/bigscreen");
    cli_result_free(&r);

    free(app);
    free(e1);
    free(e2);
    free(e3);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_flatpak_shows_host_names);
    return test_report();
}
