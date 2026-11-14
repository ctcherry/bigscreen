/* The shared half of the CLI test seam: the env's tree, files, and running
 * bigscreen. Anything per-OS goes through cli_harness_os.h; the fake source
 * is fake_source.c. */
#include "cli_harness.h"

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli_harness_os.h"
#include "core/util.h"

/* How long a run may take after its output ends before it counts as hung
 * (Meson's own timeout for a whole test file is 30 s). */
#define WAIT_MS 20000

_Noreturn void cli_die(const char *what)
{
    if (errno)
        perror(what);
    else
        fprintf(stderr, "%s\n", what);
    exit(99);
}

void cli_mkdirs(const char *path)
{
    char *p = bs_xstrdup(path);
    for (char *q = p + 1; *q; q++) {
        if (*q != '/' && *q != '\\')
            continue;
        char sep = *q;
        *q = '\0';
        if (!cli_os_mkdir(p))
            cli_die(p);
        *q = sep;
    }
    if (!cli_os_mkdir(p))
        cli_die(p);
    free(p);
}

cli_env *cli_env_new(void)
{
    cli_env *env = bs_xcalloc(1, sizeof *env);
    env->root = cli_os_make_temp_dir();
    env->home = bs_path_join(cli_path_style(), env->root, "home");
    env->runtime_dir = bs_path_join(cli_path_style(), env->root, "run");
    cli_os_env_layout(env);
    cli_mkdirs(env->home);
    cli_mkdirs(env->runtime_dir);
    return env;
}

void cli_env_free(cli_env *env)
{
    for (int i = 0; i < env->source_count; i++)
        cli_source_stop(env->sources[i]);
    cli_os_delete_tree(env->root);
    free(env->root);
    free(env->home);
    free(env->config_home);
    free(env->cache_home);
    free(env->data_home);
    free(env->state_home);
    free(env->config_path);
    free(env->log_path);
    free(env->cache_dir);
    free(env->shown_config);
    free(env->shown_cache);
    free(env->shown_data);
    free(env->shown_state);
    free(env->runtime_dir);
    free(env->appdata);
    free(env->localappdata);
    free(env);
}

void cli_write_file(const char *path, const char *contents, unsigned mode)
{
    char *dir = bs_path_dirname(cli_path_style(), path);
    cli_mkdirs(dir);
    free(dir);
    cli_os_chmod(path, 0600); /* a test may have locked an earlier one */
    cli_os_remove(path);
    FILE *f = cli_os_fopen(path, "wb");
    if (!f)
        cli_die(path);
    fputs(contents, f);
    if (fclose(f) != 0)
        cli_die(path);
    cli_os_chmod(path, mode);
}

char *cli_env_write(cli_env *env, const char *relpath, const char *contents, unsigned mode)
{
    char *path = bs_path_join(cli_path_style(), env->root, relpath);
    cli_write_file(path, contents, mode);
    return path;
}

void cli_env_write_config(cli_env *env, const char *toml, unsigned mode) { cli_write_file(env->config_path, toml, mode); }

char *cli_env_mkdir(cli_env *env, const char *relpath)
{
    char *path = bs_path_join(cli_path_style(), env->root, relpath);
    cli_mkdirs(path);
    return path;
}

char *cli_read_file(const char *path)
{
    FILE *f = cli_os_fopen(path, "rb");
    if (!f)
        return NULL;
    size_t cap = 4096, len = 0;
    char *buf = bs_xmalloc(cap);
    size_t n;
    while ((n = fread(buf + len, 1, cap - len - 1, f)) > 0) {
        len += n;
        if (cap - len - 1 == 0)
            buf = bs_xrealloc(buf, cap *= 2);
    }
    buf[len] = '\0';
    fclose(f);
    return buf;
}

char *cli_display_path(const char *path) { return cli_os_display_path(path); }

bs_path_style cli_path_style(void) { return cli_os_path_style(); }

/* The base variables, then the env's own, then `extra` ("NAME=value";
 * NAME=- leaves NAME out); NULL-terminated, free with free_envp. A later
 * one replaces an earlier one with the same NAME. */
static char **build_envp(const cli_env *env, const char *const *extra)
{
    char **base = cli_os_base_env(env);
    size_t nbase = 0, nextra = 0;
    while (base[nbase])
        nbase++;
    while (extra && extra[nextra])
        nextra++;
    const char *own[] = {env->no_display ? "SDL_VIDEO_DRIVER=dummy" : NULL};
    size_t nown = own[0] ? 1 : 0;

    char **envp = bs_xcalloc(nbase + nown + nextra + 1, sizeof *envp);
    size_t n = 0;
    for (size_t i = 0; i < nbase + nown + nextra; i++) {
        const char *var = i < nbase ? base[i] : i < nbase + nown ? own[i - nbase] : extra[i - nbase - nown];
        size_t key = strcspn(var, "=") + 1;
        for (size_t j = 0; j < n; j++)
            if (strncmp(envp[j], var, key) == 0) {
                free(envp[j]);
                envp[j] = envp[--n];
                break;
            }
        if (strcmp(var + key - 1, "=-") != 0)
            envp[n++] = bs_xstrdup(var);
    }
    envp[n] = NULL;
    for (size_t i = 0; i < nbase; i++)
        free(base[i]);
    free(base);
    return envp;
}

static void free_envp(char **envp)
{
    for (char **e = envp; *e; e++)
        free(*e);
    free(envp);
}

static const char *bigscreen_bin(void)
{
    const char *bin = getenv("BIGSCREEN_BIN");
    if (!bin)
        cli_die("BIGSCREEN_BIN is not set");
    return bin;
}

/* Waits for p's exit code; a hung child is ended and counts as -1. */
static int wait_exit(cli_os_proc *p)
{
    int code = -1;
    if (!cli_os_proc_wait(p, WAIT_MS, &code)) {
        fprintf(stderr, "cli_harness: the child didn't exit within %d ms; ending it\n", WAIT_MS);
        cli_os_proc_terminate(p);
        cli_os_proc_wait(p, -1, &code);
        code = -1;
    }
    return code;
}

/* Windows' text-mode stdout ends lines with CRLF; tests expect "\n". */
static void lf_lines(char *text)
{
    char *o = text;
    for (const char *p = text; *p; p++)
        if (!(p[0] == '\r' && p[1] == '\n'))
            *o++ = *p;
    *o = '\0';
}

cli_result cli_run(cli_env *env, ...)
{
    const char *bin = bigscreen_bin();
    const char *argv[32] = {bin};
    int argc = 1;
    va_list ap;
    va_start(ap, env);
    const char *a;
    while ((a = va_arg(ap, const char *)) && argc < 31)
        argv[argc++] = a;
    va_end(ap);
    argv[argc] = NULL;

    char **envp = build_envp(env, NULL);
    cli_os_proc *p = cli_os_spawn(&(cli_os_spawn_args){.bin = bin, .argv = argv, .envp = envp});
    free_envp(envp);
    cli_result r = {0};
    cli_os_proc_read_all(p, &r.out, &r.err);
    lf_lines(r.out);
    lf_lines(r.err);
    r.exit_code = wait_exit(p);
    cli_os_proc_free(p);
    return r;
}

void cli_result_free(cli_result *result)
{
    free(result->out);
    free(result->err);
    *result = (cli_result){0};
}

/* ---- Background processes ------------------------------------------------ */

struct cli_proc {
    cli_os_proc *os;
    char *out_path;
    char *err_path;
};

cli_proc *cli_spawn(cli_env *env, const char *bin, const char *const *extra_env, ...)
{
    static int count;
    if (!bin)
        bin = bigscreen_bin();
    const char *argv[32] = {bin};
    int argc = 1;
    va_list ap;
    va_start(ap, extra_env);
    const char *a;
    while ((a = va_arg(ap, const char *)) && argc < 31)
        argv[argc++] = a;
    va_end(ap);
    argv[argc] = NULL;

    cli_proc *p = bs_xcalloc(1, sizeof *p);
    p->out_path = bs_xasprintf("%s/proc-%d.out", env->root, count);
    p->err_path = bs_xasprintf("%s/proc-%d.err", env->root, count++);
    char **envp = build_envp(env, extra_env);
    p->os = cli_os_spawn(&(cli_os_spawn_args){
        .bin = bin, .argv = argv, .envp = envp, .out_path = p->out_path, .err_path = p->err_path});
    free_envp(envp);
    return p;
}

cli_os_proc *cli_proc_os(const cli_proc *p) { return p->os; }

const char *cli_proc_err_path(const cli_proc *p) { return p->err_path; }

const char *cli_proc_out_path(const cli_proc *p) { return p->out_path; }

void cli_proc_close(cli_proc *p) { cli_os_proc_close(p->os); }

void cli_proc_terminate(cli_proc *p) { cli_os_proc_terminate(p->os); }

cli_result cli_proc_wait(cli_proc *p)
{
    int code = wait_exit(p->os);
    cli_os_proc_free(p->os);
    char *out = cli_read_file(p->out_path), *err = cli_read_file(p->err_path);
    cli_result r = {
        .exit_code = code,
        .out = out ? out : bs_xstrdup(""),
        .err = err ? err : bs_xstrdup(""),
    };
    lf_lines(r.out);
    lf_lines(r.err);
    free(p->out_path);
    free(p->err_path);
    free(p);
    return r;
}

bool cli_wait_for(const char *path, const char *needle, int timeout_ms)
{
    for (int waited = 0;; waited += 10) {
        char *text = cli_read_file(path);
        bool found = text && strstr(text, needle);
        free(text);
        if (found)
            return true;
        if (waited >= timeout_ms)
            return false;
        cli_os_sleep_ms(10);
    }
}

char *cli_unreachable_url(void) { return bs_xasprintf("http://127.0.0.1:%d", cli_os_free_port()); }
