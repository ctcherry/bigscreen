/* First launch: no config file means the commented template is written.
 * Its mode (0600) is checked in test_cli_permissions_posix.c. */
#include <stdlib.h>

#include "../test.h"
#include "cli_harness.h"

/* The first-launch sentence, with the config path as bigscreen shows it. */
static void check_needs_setup(const cli_env *env, const char *out)
{
    char *line = bs_xasprintf("bigscreen needs setting up: edit %s, then run bigscreen paths.", env->shown_config);
    CHECK_CONTAINS(out, line);
    free(line);
}

static void test_first_launch_writes_the_template(void)
{
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1);
    check_needs_setup(env, r.out);
    char *written = cli_read_file(env->config_path);
    CHECK(written != NULL);
    CHECK_CONTAINS(written, "[sonarr]");
    CHECK_CONTAINS(written, "#url = \"http://nas:8989\"");
    CHECK_CONTAINS(written, "[[path_map]]");
    CHECK_CONTAINS(written, "#watched_threshold = 90");
    /* The prose names this OS's log folder. */
    CHECK_CONTAINS(written, cli_path_style() == BS_PATH_WINDOWS ? "%LOCALAPPDATA%\\bigscreen" : "$XDG_STATE_HOME");
    free(written);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_existing_config_is_never_overwritten(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, "# mine\n", 0600);
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_NOT_CONTAINS(r.out, "needs setting up");
    CHECK_CONTAINS(r.out, "[sonarr] is missing.");
    char *after = cli_read_file(env->config_path);
    CHECK_STR(after, "# mine\n");
    free(after);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_check_with_no_config_also_writes_the_template(void)
{
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    check_needs_setup(env, r.out);
    char *written = cli_read_file(env->config_path);
    CHECK(written != NULL);
    free(written);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_check_on_the_untouched_template_names_the_required_keys(void)
{
    cli_env *env = cli_env_new();
    cli_result first = cli_run(env, NULL);
    cli_result_free(&first);
    cli_result r = cli_run(env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "✗ sonarr.url is missing. Add url = \"http://<host>:8989\" under [sonarr].");
    CHECK_CONTAINS(r.out, "✗ radarr.url is missing. Add url = \"http://<host>:7878\" under [radarr].");
    CHECK_CONTAINS(r.out, "✗ sonarr.api_key is missing.");
    CHECK_CONTAINS(r.out, "✗ radarr.api_key is missing.");
    CHECK_CONTAINS(r.out, "Startup checks failed: 4 problems.");
    CHECK_NOT_CONTAINS(r.out, "! ");
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_config_flag_writes_the_template_at_that_path(void)
{
    cli_env *env = cli_env_new();
    char *dir = cli_env_mkdir(env, "elsewhere");
    char *path = bs_path_join(cli_path_style(), dir, "bs.toml");
    cli_result r = cli_run(env, "--config", path, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "bigscreen needs setting up: edit ");
    char *shown = cli_display_path(path);
    CHECK_CONTAINS(r.out, shown);
    free(shown);
    char *written = cli_read_file(path);
    CHECK(written != NULL);
    char *default_config = cli_read_file(env->config_path);
    CHECK(default_config == NULL);
    free(written);
    free(default_config);
    free(path);
    free(dir);
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_first_launch_writes_the_template);
    RUN(test_existing_config_is_never_overwritten);
    RUN(test_check_with_no_config_also_writes_the_template);
    RUN(test_check_on_the_untouched_template_names_the_required_keys);
    RUN(test_config_flag_writes_the_template_at_that_path);
    return test_report();
}
