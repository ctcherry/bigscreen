/* Logging: stderr plus $XDG_STATE_HOME/bigscreen/bigscreen.log at log_level. */
#include <stdlib.h>

#include "../test.h"
#include "core/bs_build_info.h"
#include "core/build_info.h"
#include "core/help.h"
#include "core/input_mapper.h"
#include "cli_harness.h"
#include "cli_harness_os.h"

#define SOURCES                                                                            \
    "[sonarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"                                 \
    "[radarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"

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
    cli_env_write_config(env, "[sonarr]\nurl = \"http://127.0.0.1:1\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n", 0600);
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
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://127.0.0.1:%d\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"
                              "[radarr]\nurl = \"http://127.0.0.1:%d\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n",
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

/* The build (version, the commit BUILD.txt states, the day it was built,
 * the Meson build type) is the log file's first line on every launch and
 * every --check, and --version prints the same (ticket 58, BT-1), so a
 * stale install or a debug build shows. */
static void test_first_log_line_names_the_build(void)
{
    const char *build = "bigscreen " BS_VERSION " (commit " BS_BUILD_COMMIT ", built " BS_BUILD_DATE
                        ", " BS_BUILD_TYPE ")";
    /* One of Meson's build types, as src/cli/meson.build passes it. */
    static const char *const types[] = {"plain", "debug", "debugoptimized", "release", "minsize"};
    bool known = strncmp(BS_BUILD_TYPE, "custom -O", 9) == 0;
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++)
        known = known || strcmp(BS_BUILD_TYPE, types[i]) == 0;
    CHECK(known);
    /* A real commit (or the Flatpak's copy of one), never a fallback, in a
     * build from a git checkout or a tree with .bigscreen-commit
     * (BS_BUILD_STAMP_EXPECTED, tests/meson.build). A tarball has neither
     * and builds as "unknown". */
#if BS_BUILD_STAMP_EXPECTED
    CHECK(strcmp(BS_BUILD_COMMIT, "unknown") != 0);
    CHECK(strlen(BS_BUILD_COMMIT) >= 7);
#endif

    cli_env *env = cli_env_new();
    cli_result v = cli_run(env, "--version", NULL);
    CHECK_INT(v.exit_code, 0);
    char *want = bs_xasprintf("%s\n", build);
    CHECK_STR(v.out, want);
    free(want);
    /* The keys overlay shows the same line (ticket 164): the help model's
     * build line is what this run of --version printed. */
    bs_input_mapper *mapper = bs_input_mapper_new(NULL, NULL, NULL);
    bs_model_help help = {0};
    bs_help_build(mapper, BS_HELP_IN_BROWSE, &help);
    char *shown = bs_xasprintf("%s\n", help.version ? help.version : "(none)");
    CHECK_STR(v.out, shown);
    CHECK_STR(bs_build_line(), build);
    free(shown);
    bs_model_help_free(&help);
    bs_input_mapper_free(mapper);
    cli_result_free(&v);

    cli_env_write_config(env, SOURCES, 0600);
    for (int i = 0; i < 2; i++) {
        cli_result r = i == 0 ? cli_run(env, NULL) : cli_run(env, "--check", NULL);
        char *log = cli_read_file(env->log_path);
        CHECK(log != NULL);
        /* The first run's line is the file's first; the second run's
         * follows the first run's lines. */
        const char *line = log ? strstr(log, "startup: bigscreen ") : NULL;
        if (i == 0)
            CHECK(line && !memchr(log, '\n', (size_t)(line - log)));
        else
            line = line ? strstr(line + 1, "startup: bigscreen ") : NULL;
        char *head = bs_xasprintf("startup: %s, config ", build);
        CHECK(line && strncmp(line, head, strlen(head)) == 0);
        CHECK_CONTAINS(r.err, head);
        free(head);
        free(log);
        cli_result_free(&r);
    }
    cli_env_free(env);
}

/* PL-16, XC-13: a log grown past 4 MB is moved to bigscreen.log.1 at the
 * next start (one generation, replacing an older .1), and the run logs to
 * a fresh file. A small log is appended to (test_log_file_is_appended). */
static void test_a_big_log_is_moved_aside_at_start(void)
{
    cli_env *env = cli_env_new();
    cli_env_write_config(env, SOURCES, 0600);
    size_t big = 4u * 1024 * 1024 + 4096;
    char *junk = malloc(big + 1);
    CHECK(junk != NULL);
    if (!junk) {
        cli_env_free(env);
        return;
    }
    memset(junk, 'x', big);
    junk[big - 1] = '\n';
    junk[big] = '\0';
    char *dir = bs_path_dirname(cli_path_style(), env->log_path);
    cli_mkdirs(dir);
    cli_write_file(env->log_path, junk, 0600);
    char *old = bs_xasprintf("%s.1", env->log_path);
    cli_write_file(old, "an older generation\n", 0600);
    cli_result r = cli_run(env, "--check", NULL);
    cli_result_free(&r);
    char *log = cli_read_file(env->log_path);
    char *aside = cli_read_file(old);
    CHECK(log && strstr(log, "startup: bigscreen ") && strlen(log) < 256 * 1024 && log[0] != 'x');
    CHECK(aside && strlen(aside) == big && aside[0] == 'x');
    free(aside);
    free(log);
    free(old);
    free(dir);
    free(junk);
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
    RUN(test_first_log_line_names_the_build);
    RUN(test_a_big_log_is_moved_aside_at_start);
    return test_report();
}
