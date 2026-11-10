/* Logging: stderr plus $XDG_STATE_HOME/bigscreen/bigscreen.log at log_level. */
#include <stdlib.h>

#include "../test.h"
#include "cli_harness.h"
#include "cli_harness_os.h"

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

/* Whether `line` starts with a local time to the millisecond and a space:
 * "2026-11-10T01:24:25.123 ". */
static bool stamped_to_the_ms(const char *line)
{
    const char *shape = "dddd-dd-ddTdd:dd:dd.ddd ";
    for (size_t i = 0; shape[i]; i++) {
        if (shape[i] == 'd' ? !(line[i] >= '0' && line[i] <= '9') : line[i] != shape[i])
            return false;
    }
    return true;
}

static void test_log_lines_are_stamped_to_the_millisecond(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, SOURCES, 0600);
    cli_result r = cli_run(env, NULL);
    char *log = cli_read_file(env->log_path);
    CHECK(log != NULL);
    CHECK(log && log[0] && stamped_to_the_ms(log));
    CHECK(r.err && stamped_to_the_ms(r.err));
    /* Every line in the file, not only the first. */
    for (const char *line = log; line && *line;) {
        CHECK(stamped_to_the_ms(line));
        const char *nl = strchr(line, '\n');
        line = nl ? nl + 1 : NULL;
    }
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

/* Each line is in the file as it is logged, not when bigscreen exits: a
 * --check held by a Catalog Source that never answers (a listener nobody
 * accepts on; the request times out after 10 s) has logged its start line
 * while it is still running. */
static void test_log_lines_reach_the_file_while_running(void)
{
    cli_env *env = cli_env_new();
    int port = 0;
    cli_sock silent = cli_os_listen(&port);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://127.0.0.1:%d\"\napi_key = \"s\"\n"
                              "[radarr]\nurl = \"http://127.0.0.1:%d\"\napi_key = \"r\"\n",
                              port, port);
    cli_env_write_config(env, toml, 0600);
    cli_proc *p = cli_spawn(env, NULL, NULL, "--check", NULL);
    CHECK(cli_wait_for(env->log_path, "info  startup: bigscreen ", 8000));
    int code = 0;
    CHECK(!cli_os_proc_wait(cli_proc_os(p), 0, &code)); /* still waiting on the source */
    cli_proc_terminate(p);
    cli_result r = cli_proc_wait(p);
    cli_result_free(&r);
    cli_os_close(silent);
    free(toml);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_launch_logs_to_stderr_and_the_log_file);
    RUN(test_log_lines_are_stamped_to_the_millisecond);
    RUN(test_log_level_filters_messages);
    RUN(test_startup_failures_are_logged);
    RUN(test_log_file_is_appended);
    RUN(test_log_lines_reach_the_file_while_running);
    return test_report();
}
