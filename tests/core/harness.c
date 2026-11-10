#include "harness.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/util.h"
#include "platform/platform.h"

const char test_minimal_config[] =
    "[sonarr]\nurl = \"http://sonarr.test:8989\"\napi_key = \"sonarr-key\"\n"
    "[radarr]\nurl = \"http://radarr.test:7878\"\napi_key = \"radarr-key\"\n";

/* Paths handed out by test_env_write/mkdir, freed with the env. */
static bs_ptr_list owned_paths;

static void die(const char *what)
{
    perror(what);
    exit(99); /* Meson treats 99 as a hard error */
}

static char *make_temp_root(void)
{
    const char *tmp = getenv("TMPDIR");
    char *tmpl = bs_xasprintf("%s/bigscreen-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(tmpl))
        die("mkdtemp");
    return tmpl;
}

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st;
    (void)flag;
    (void)ftw;
    return remove(path);
}

static void make_dirs(const char *path)
{
    int err = bs_posix_fs()->make_dirs(NULL, path, 0700);
    if (err) {
        fprintf(stderr, "make_dirs %s: %s\n", path, strerror(err));
        exit(99);
    }
}

/* The stand-in for SDL_GetKeyFromName: every name is known except those
 * containing "bogus". */
static bool fake_key_name_known(const char *name) { return !strstr(name, "bogus"); }

test_env *test_env_new(void)
{
    bs_input_set_key_name_known(fake_key_name_known);
    test_env *env = bs_xcalloc(1, sizeof *env);
    env->root = make_temp_root();
    env->config_path = bs_path_join(BS_PATH_POSIX, env->root, "config/bigscreen/config.toml");
    env->share_dir = bs_path_join(BS_PATH_POSIX, env->root, "share");
    env->dirs.cache = bs_path_join(BS_PATH_POSIX, env->root, "cache/bigscreen");
    env->dirs.data = bs_path_join(BS_PATH_POSIX, env->root, "data/bigscreen");
    env->dirs.state = bs_path_join(BS_PATH_POSIX, env->root, "state/bigscreen");
    make_dirs(env->share_dir);

    fake_clock_init(&env->clock);
    fake_fs_init(&env->fs);
    fake_http_init(&env->http);
    /* A reachable Sonarr with no Series, unless a test serves its own (later
     * routes win): otherwise every Movie test would also see a "can't reach
     * Sonarr" Notice. */
    fake_http_respond(&env->http, FAKE_SONARR_SERIES_URL, 200, "[]");
    fake_player_init(&env->player);
    fake_display_init(&env->display);
    fake_artwork_init(&env->artwork);
    env->http.core = &env->core;
    env->fs.core = &env->core;
    env->ports = (bs_ports){
        .clock = &env->clock.port,
        .fs = &env->fs.port,
        .http = &env->http.port,
        .player = &env->player.port,
        .display = &env->display.port,
        .artwork = &env->artwork.port,
    };
    return env;
}

void test_env_free(test_env *env)
{
    test_env_stop(env);
    bs_startup_free(env->startup);
    bs_config_result_free(env->config_result);
    fake_fs_free(&env->fs);
    fake_http_free(&env->http);
    fake_player_free(&env->player);
    fake_display_free(&env->display);
    fake_artwork_free(&env->artwork);
    nftw(env->root, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    free(env->root);
    free(env->config_path);
    free(env->share_dir);
    free(env->dirs.cache);
    free(env->dirs.data);
    free(env->dirs.state);
    free(env);
    bs_ptr_list_clear(&owned_paths, free);
}

const char *test_env_mkdir(test_env *env, const char *relpath)
{
    char *path = bs_path_join(BS_PATH_POSIX, env->root, relpath);
    make_dirs(path);
    bs_ptr_list_push(&owned_paths, path);
    return path;
}

const char *test_env_write(test_env *env, const char *relpath, const char *contents, unsigned mode)
{
    char *path = bs_path_join(BS_PATH_POSIX, env->root, relpath);
    char *dir = bs_path_dirname(BS_PATH_POSIX, path);
    make_dirs(dir);
    free(dir);
    unlink(path);
    FILE *f = fopen(path, "w");
    if (!f)
        die(path);
    fputs(contents, f);
    fclose(f);
    if (chmod(path, (mode_t)mode) != 0)
        die("chmod");
    bs_ptr_list_push(&owned_paths, path);
    return path;
}

const bs_config_result *test_env_load_config(test_env *env, const char *toml)
{
    test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
    bs_config_result_free(env->config_result);
    env->config_result = bs_config_load(&env->fs.port, NULL, env->config_path);
    return env->config_result;
}

int test_start_section = -1;

void test_open_section(bs_core *core, bs_rail_section section)
{
    const bs_screen_model *m = bs_core_model(core);
    /* A first launch (empty stores) shows "Getting your library…" until the
     * startup sync is in: let it run first, as the Household would wait. */
    if (m->screen_count && bs_model_top(m)->kind == BS_SCREEN_library_wait) {
        bs_core_tick(core);
        m = bs_core_model(core);
    }
    if (!m->screen_count || m->screen_count != 1 || bs_model_top(m)->kind == BS_SCREEN_error_page ||
        bs_model_top(m)->kind == BS_SCREEN_library_wait)
        return;
    for (int guard = 0; guard < 64 && !bs_core_model(core)->rail.focused; guard++)
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_LEFT});
    for (int guard = 0; guard < 8 && bs_core_model(core)->rail.focus_entry > (int)section; guard++)
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_UP});
    for (int guard = 0; guard < 8 && bs_core_model(core)->rail.focus_entry < (int)section; guard++)
        bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_DOWN});
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_SELECT});
}

static bs_core *opened(bs_core *core)
{
    if (core && test_start_section >= 0)
        test_open_section(core, (bs_rail_section)test_start_section);
    return core;
}

bs_core *test_env_start(test_env *env)
{
    if (!env->config_result)
        test_env_load_config(env, test_minimal_config);
    if (!env->config_result->config) {
        for (size_t i = 0; i < env->config_result->diags.count; i++)
            fprintf(stderr, "config: %s\n", env->config_result->diags.items[i].message);
        exit(99);
    }
    test_env_stop(env);
    bs_diags diags = {0};
    env->core = bs_core_open(
        &(bs_core_init){.config = env->config_result->config, .ports = &env->ports, .dirs = &env->dirs,
                       .run_background_checks = env->run_background_checks},
        &diags);
    for (size_t i = 0; i < diags.count; i++)
        fprintf(stderr, "core: %s\n", diags.items[i].message);
    bs_diags_clear(&diags);
    return opened(env->core);
}

bs_core *test_env_launch(test_env *env)
{
    test_env_stop(env);
    bs_startup_free(env->startup);
    bs_paths paths = {.config_file = env->config_path, .dirs = env->dirs};
    env->startup = bs_startup_run_blocking(&env->fs.port, &paths, env->config_path);
    env->core = bs_core_open_for_startup(env->startup, &env->ports, &env->dirs, env->run_background_checks);
    return opened(env->core);
}

void test_env_stop(test_env *env)
{
    bs_core_close(env->core);
    env->core = NULL;
}
