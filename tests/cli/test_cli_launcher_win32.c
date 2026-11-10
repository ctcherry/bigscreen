/* bigscreen.com, the console launcher (Windows only): it runs bigscreen.exe
 * beside it with the same arguments, and passes the app's stdout, stderr
 * and exit code through, with non-ASCII arguments intact. Each case runs
 * the same command through the launcher and straight against the exe, and
 * expects the same answer. Ctrl+C through the launcher needs a real
 * console: it is on the hardware checklist. Meson passes the launcher's
 * path in $BIGSCREEN_COM. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "../test.h"
#include "cli_harness.h"

static const char *com_path(void)
{
    const char *com = getenv("BIGSCREEN_COM");
    if (!com) {
        fprintf(stderr, "BIGSCREEN_COM is not set\n");
        exit(99);
    }
    return com;
}

/* Writes a file at a UTF-8 path. (The harness's writer goes through
 * fopen, which reads paths in the test exe's ANSI code page.) */
static void write_utf8_path(const char *path, const char *contents)
{
    wchar_t wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) {
        fprintf(stderr, "bad path %s\n", path);
        exit(99);
    }
    FILE *f = _wfopen(wpath, L"wb");
    if (!f || fputs(contents, f) < 0 || fclose(f) != 0) {
        fprintf(stderr, "couldn't write %s\n", path);
        exit(99);
    }
}

/* The log lines in `text` without their leading "2026-11-10T01:24:24.123 "
 * times, so two runs a second apart compare equal. Free it. */
static char *untimed(const char *text)
{
    char *out = bs_xstrdup(text);
    char *w = out;
    for (const char *r = text; *r;) {
        if (strlen(r) > 24 && r[4] == '-' && r[7] == '-' && r[10] == 'T' && r[13] == ':' && r[16] == ':' &&
            r[19] == '.' && r[23] == ' ')
            r += 24;
        while (*r && *r != '\n')
            *w++ = *r++;
        if (*r)
            *w++ = *r++;
    }
    *w = '\0';
    return out;
}

/* Runs the launcher with output in files (cli_spawn) and waits. */
#define RUN_COM(env, ...) cli_proc_wait(cli_spawn((env), com_path(), NULL, __VA_ARGS__, NULL))

static void test_stdout_and_exit_0_pass_through(void)
{
    cli_env *env = cli_env_new();
    cli_result direct = cli_run(env, "--help", NULL);
    cli_result via = RUN_COM(env, "--help");
    CHECK_INT(via.exit_code, 0);
    CHECK_CONTAINS(via.out, "Usage: bigscreen [--config <path>]");
    CHECK_STR(via.out, direct.out);
    CHECK_STR(via.err, "");
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

static void test_stderr_exit_code_and_utf8_args_pass_through(void)
{
    cli_env *env = cli_env_new();
    const char *arg = "--caf\xc3\xa9-\xe6\x98\xa0\xe7\x94\xbb-\xf0\x9f\x8e\xac"; /* --café-映画-🎬 */
    cli_result direct = cli_run(env, arg, NULL);
    cli_result via = RUN_COM(env, arg);
    CHECK_INT(direct.exit_code, 2);
    CHECK_INT(via.exit_code, 2);
    char *expected = bs_xasprintf("bigscreen: unknown option \"%s\".", arg);
    CHECK_CONTAINS(via.err, expected);
    {
        char *a = untimed(via.err), *b = untimed(direct.err);
        CHECK_STR(a, b);
        free(a);
        free(b);
    }
    CHECK_STR(via.out, "");
    free(expected);
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

/* A path with spaces and non-ASCII letters reaches the app as one argument
 * and opens: the config there is the one --check reads. */
static void test_utf8_path_argument_opens_the_file(void)
{
    cli_env *env = cli_env_new();
    char *dir = cli_env_mkdir(env, "Fichiers t\xc3\xa9l\xc3\xa9");
    char *config = bs_xasprintf("%s/\xe8\xa8\xad\xe5\xae\x9a config.toml", dir); /* 設定 */
    write_utf8_path(config, "[sonarr\n");
    cli_result direct = cli_run(env, "--check", "--config", config, NULL);
    cli_result via = RUN_COM(env, "--check", "--config", config);
    CHECK_INT(direct.exit_code, 1);
    CHECK_INT(via.exit_code, 1);
    CHECK_STR(via.out, direct.out);
    {
        char *a = untimed(via.err), *b = untimed(direct.err);
        CHECK_STR(a, b);
        free(a);
        free(b);
    }
    /* Read and refused for its syntax, not reported missing. */
    CHECK_NOT_CONTAINS(via.out, "not found");
    char *shown = cli_display_path(config);
    CHECK(strstr(via.out, shown) || strstr(via.err, shown));
    free(shown);
    free(config);
    free(dir);
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

/* Output larger than a pipe's buffer, through pipes on both sides (as when
 * a console's output is piped on), arrives whole. */
static void test_output_through_pipes_arrives_whole(void)
{
    cli_env *env = cli_env_new();
    cli_result direct = cli_run(env, "--help", NULL);
    /* cli_run reads the binary's stdout and stderr through pipes. */
    if (_putenv_s("BIGSCREEN_BIN", com_path()) != 0) {
        fprintf(stderr, "_putenv_s failed\n");
        exit(99);
    }
    cli_result via = cli_run(env, "--help", NULL);
    CHECK_INT(via.exit_code, 0);
    CHECK_STR(via.out, direct.out);
    cli_result_free(&direct);
    cli_result_free(&via);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_stdout_and_exit_0_pass_through);
    RUN(test_stderr_exit_code_and_utf8_args_pass_through);
    RUN(test_utf8_path_argument_opens_the_file);
    RUN(test_output_through_pipes_arrives_whole);
    return test_report();
}
