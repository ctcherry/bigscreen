/* The CLI harness's own children (Codex R3U-2): they keep the test's
 * sanitizer settings. check.sh's asan stage turns on ASan's
 * detect_invalid_pointer_pairs in ASAN_OPTIONS (ticket 182); a child that
 * lost it would skip the pointer-pair check. The fake app
 * (fake_supervised_app.c, $FAKE_APP_BIN) makes an invalid pointer pair on
 * request, so in that stage the child must be stopped by ASan. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "cli_harness_os.h"
#include "core/util.h"

/* The entry NAME=... in a NULL-terminated envp, or NULL. */
static const char *find_var(char **envp, const char *name)
{
    size_t len = strlen(name);
    for (size_t i = 0; envp[i]; i++)
        if (strncmp(envp[i], name, len) == 0 && envp[i][len] == '=')
            return envp[i] + len + 1;
    return NULL;
}

static void free_env(char **envp)
{
    for (size_t i = 0; envp[i]; i++)
        free(envp[i]);
    free(envp);
}

static void test_the_base_env_passes_the_sanitizer_settings(void)
{
    char *asan = getenv("ASAN_OPTIONS") ? bs_xstrdup(getenv("ASAN_OPTIONS")) : NULL;
    char *ubsan = getenv("UBSAN_OPTIONS") ? bs_xstrdup(getenv("UBSAN_OPTIONS")) : NULL;
    cli_env *env = cli_env_new();

    setenv("ASAN_OPTIONS", asan ? asan : "verbosity=0", 1);
    setenv("UBSAN_OPTIONS", "print_stacktrace=1", 1);
    char **envp = cli_os_base_env(env);
    const char *a = find_var(envp, "ASAN_OPTIONS"), *u = find_var(envp, "UBSAN_OPTIONS");
    CHECK_STR(a ? a : "(none)", asan ? asan : "verbosity=0");
    CHECK_STR(u ? u : "(none)", "print_stacktrace=1");
    CHECK(find_var(envp, "HOME") != NULL);
    free_env(envp);

    unsetenv("UBSAN_OPTIONS");
    envp = cli_os_base_env(env);
    CHECK(find_var(envp, "UBSAN_OPTIONS") == NULL); /* none set, none given */
    free_env(envp);

    if (asan)
        setenv("ASAN_OPTIONS", asan, 1);
    else
        unsetenv("ASAN_OPTIONS");
    if (ubsan)
        setenv("UBSAN_OPTIONS", ubsan, 1);
    cli_env_free(env);
    free(asan);
    free(ubsan);
}

static void test_a_childs_invalid_pointer_pair_is_caught(void)
{
    const char *asan = getenv("ASAN_OPTIONS");
    if (!asan || !strstr(asan, "detect_invalid_pointer_pairs=1")) {
        fprintf(stderr, "  skipped: ASAN_OPTIONS has no detect_invalid_pointer_pairs=1 (check.sh's asan stage sets it)\n");
        return;
    }
    const char *bin = getenv("FAKE_APP_BIN");
    if (!bin) {
        fprintf(stderr, "FAKE_APP_BIN is not set (meson does this)\n");
        exit(99);
    }
    cli_env *env = cli_env_new();
    const char *extra[] = {"FAKE_APP_POINTER_PAIR=1", NULL};
    cli_result r = cli_proc_wait(cli_spawn(env, bin, extra, NULL));
    if (r.exit_code == 2) {
        fprintf(stderr, "  skipped: the fake app was built without -fsanitize=pointer-compare\n");
    } else {
        fprintf(stderr, "  a child's < between two heap blocks: exit %d, ASan %s\n", r.exit_code,
                strstr(r.err, "invalid-pointer-pair") ? "reported invalid-pointer-pair" : "said nothing");
        CHECK(r.exit_code != 0);
        CHECK_CONTAINS(r.err, "invalid-pointer-pair");
    }
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_the_base_env_passes_the_sanitizer_settings);
    RUN(test_a_childs_invalid_pointer_pair_is_caught);
    return test_report();
}
