/* Logging: stderr plus $XDG_STATE_HOME/bigscreen/bigscreen.log at log_level. */
#include <stdlib.h>

#include "../test.h"
#include "cli_harness.h"

#define SOURCES                                                                            \
    "[sonarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"s\"\n"                                 \
    "[radarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"r\"\n"

static void test_launch_logs_to_stderr_and_the_log_file(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, "log_level = \"debug\"\n" SOURCES, 0600);
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1); /* no display in tests, so no window (test_cli_launch) */
    char *log = cli_read_file(env->log_path);
    CHECK(log != NULL);
    CHECK_CONTAINS(log, "info  startup: bigscreen ");
    CHECK_CONTAINS(log, "debug core: ");
    CHECK_CONTAINS(r.err, "info  startup: bigscreen ");
    CHECK_CONTAINS(r.err, "debug core: ");
    free(log);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_log_level_filters_messages(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, "log_level = \"warn\"\n" SOURCES, 0600);
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1); /* no display in tests, so no window (test_cli_launch) */
    char *log = cli_read_file(env->log_path);
    CHECK(log != NULL);
    CHECK_NOT_CONTAINS(log, " info ");
    CHECK_NOT_CONTAINS(log, " debug ");
    CHECK_NOT_CONTAINS(r.err, " debug ");
    free(log);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_startup_failures_are_logged(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, "[sonarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"s\"\n", 0600);
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "[radarr] is missing.");
    char *log = cli_read_file(env->log_path);
    CHECK_CONTAINS(log, "error startup: [radarr] is missing.");
    CHECK_CONTAINS(r.err, "error startup: [radarr] is missing.");
    free(log);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_log_file_is_appended(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, SOURCES, 0600);
    cli_result r = cli_run(env, NULL);
    cli_result_free(&r);
    r = cli_run(env, "--check", NULL);
    cli_result_free(&r);
    char *log = cli_read_file(env->log_path);
    CHECK(log != NULL);
    const char *first = log ? strstr(log, "startup: bigscreen ") : NULL;
    CHECK(first && strstr(first + 1, "startup: bigscreen "));
    free(log);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_launch_logs_to_stderr_and_the_log_file);
    RUN(test_log_level_filters_messages);
    RUN(test_startup_failures_are_logged);
    RUN(test_log_file_is_appended);
    return test_report();
}
