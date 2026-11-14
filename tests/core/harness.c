#include "harness.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"
#include "harness_os.h"
#include "osfile/osfile.h"

const char test_minimal_config[] =
    "[sonarr]\nurl = \"http://sonarr.test:8989\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"
    "[radarr]\nurl = \"http://radarr.test:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n";

/* Paths handed out by test_env_write/mkdir, freed with the env. */
static bs_ptr_list owned_paths;

static void die(const char *what)
{
    perror(what);
    exit(99); /* Meson treats 99 as a hard error */
}

static void make_dirs(const char *path)
{
    int err = harness_os_real_fs()->make_dirs(NULL, path, 0700);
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
    env->root = harness_os_temp_root();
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
    harness_os_remove_tree(env->root);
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
    /* Through the real fs port, so UTF-8 names work on every OS. */
    const bs_fs_port *real = harness_os_real_fs();
    bs_osfile_remove(path);
    int err = real->create_file(real->self, path, contents, strlen(contents), 0600);
    if (err) {
        fprintf(stderr, "create %s: %s\n", path, strerror(err));
        exit(99);
    }
    if (!harness_os_set_mode(path, mode))
        die("chmod");
    bs_ptr_list_push(&owned_paths, path);
    return path;
}

const bs_config_result *test_env_load_config(test_env *env, const char *toml)
{
    test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
    bs_config_result_free(env->config_result);
    env->config_result = bs_config_load(&env->fs.port, NULL, NULL, env->config_path, false);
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

bool test_answer_stop(bs_core *core)
{
    const bs_screen_model *m = bs_core_model(core);
    if (!m->overlay.active || m->overlay.kind != BS_SCREEN_exit_confirm || !m->overlay.title ||
        strcmp(m->overlay.title, "Stop watching?") != 0)
        return false;
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_RIGHT});
    bs_core_on_action(core, &(bs_action_event){.action = BS_ACTION_SELECT});
    return true;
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

void test_settle(test_env *env)
{
    for (int i = 0; i < 1000 && env->core; i++) {
        int64_t due = bs_core_next_deadline_ms(env->core);
        if (due < 0 || due > env->clock.monotonic_ms)
            return;
        bs_core_tick(env->core);
    }
}

void test_env_stop(test_env *env)
{
    bs_core_close(env->core);
    env->core = NULL;
}
