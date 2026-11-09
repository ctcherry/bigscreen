#include "cli_harness.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/util.h"

static void die(const char *what)
{
    perror(what);
    exit(99);
}

static void mkdirs(const char *path)
{
    char *p = bs_xstrdup(path);
    for (char *q = p + 1; *q; q++) {
        if (*q != '/')
            continue;
        *q = '\0';
        if (mkdir(p, 0700) != 0 && errno != EEXIST)
            die(p);
        *q = '/';
    }
    if (mkdir(p, 0700) != 0 && errno != EEXIST)
        die(p);
    free(p);
}

cli_env *cli_env_new(void)
{
    cli_env *env = bs_xcalloc(1, sizeof *env);
    const char *tmp = getenv("TMPDIR");
    env->root = bs_xasprintf("%s/bigscreen-cli-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(env->root))
        die("mkdtemp");
    env->home = bs_path_join(env->root, "home");
    env->config_home = bs_path_join(env->home, ".config");
    env->cache_home = bs_path_join(env->home, ".cache");
    env->data_home = bs_path_join(env->home, ".local/share");
    env->state_home = bs_path_join(env->home, ".local/state");
    env->config_path = bs_path_join(env->config_home, "bigscreen/config.toml");
    env->log_path = bs_path_join(env->state_home, "bigscreen/bigscreen.log");
    mkdirs(env->home);
    return env;
}

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st;
    (void)flag;
    (void)ftw;
    chmod(path, 0700); /* tests may have made dirs unwritable */
    return remove(path);
}

static int unlock_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)ftw;
    if (flag == FTW_D || flag == FTW_DNR)
        chmod(path, 0700);
    (void)st;
    return 0;
}

void cli_env_free(cli_env *env)
{
    nftw(env->root, unlock_entry, 16, FTW_PHYS);
    nftw(env->root, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    free(env->root);
    free(env->home);
    free(env->config_home);
    free(env->cache_home);
    free(env->data_home);
    free(env->state_home);
    free(env->config_path);
    free(env->log_path);
    free(env);
}

static void write_file(const char *path, const char *contents, unsigned mode)
{
    char *dir = bs_path_dirname(path);
    mkdirs(dir);
    free(dir);
    unlink(path);
    FILE *f = fopen(path, "w");
    if (!f)
        die(path);
    fputs(contents, f);
    fclose(f);
    if (chmod(path, (mode_t)mode) != 0)
        die("chmod");
}

char *cli_env_write(cli_env *env, const char *relpath, const char *contents, unsigned mode)
{
    char *path = bs_path_join(env->root, relpath);
    write_file(path, contents, mode);
    return path;
}

void cli_env_write_config(cli_env *env, const char *toml, unsigned mode) { write_file(env->config_path, toml, mode); }

char *cli_env_mkdir(cli_env *env, const char *relpath)
{
    char *path = bs_path_join(env->root, relpath);
    mkdirs(path);
    return path;
}

char *cli_read_file(const char *path)
{
    FILE *f = fopen(path, "r");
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

typedef struct capture {
    char *data;
    size_t len, cap;
} capture;

static bool drain(int fd, capture *c)
{
    if (c->cap - c->len < 4097) {
        c->cap = c->cap ? c->cap * 2 : 8192;
        c->data = bs_xrealloc(c->data, c->cap);
    }
    ssize_t n = read(fd, c->data + c->len, c->cap - c->len - 1);
    if (n > 0) {
        c->len += (size_t)n;
        c->data[c->len] = '\0';
        return true;
    }
    return n < 0 && errno == EINTR;
}

cli_result cli_run(cli_env *env, ...)
{
    const char *bin = getenv("BIGSCREEN_BIN");
    if (!bin)
        die("BIGSCREEN_BIN is not set");

    const char *argv[32] = {bin};
    int argc = 1;
    va_list ap;
    va_start(ap, env);
    const char *a;
    while ((a = va_arg(ap, const char *)) && argc < 31)
        argv[argc++] = a;
    va_end(ap);
    argv[argc] = NULL;

    char *envp[] = {
        bs_xasprintf("HOME=%s", env->home),
        bs_xasprintf("XDG_CONFIG_HOME=%s", env->config_home),
        bs_xasprintf("XDG_CACHE_HOME=%s", env->cache_home),
        bs_xasprintf("XDG_DATA_HOME=%s", env->data_home),
        bs_xasprintf("XDG_STATE_HOME=%s", env->state_home),
        bs_xstrdup("PATH=/usr/bin:/bin"),
        bs_xstrdup("LC_ALL=C.UTF-8"),
        NULL,
    };

    int out_pipe[2], err_pipe[2];
    if (pipe2(out_pipe, O_CLOEXEC) != 0 || pipe2(err_pipe, O_CLOEXEC) != 0)
        die("pipe");
    pid_t pid = fork();
    if (pid < 0)
        die("fork");
    if (pid == 0) {
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        execve(bin, (char *const *)argv, envp);
        _exit(127);
    }
    close(out_pipe[1]);
    close(err_pipe[1]);

    capture out = {.data = bs_xcalloc(1, 8192), .cap = 8192};
    capture err = {.data = bs_xcalloc(1, 8192), .cap = 8192};
    struct pollfd fds[2] = {{.fd = out_pipe[0], .events = POLLIN}, {.fd = err_pipe[0], .events = POLLIN}};
    int open_fds = 2;
    while (open_fds > 0) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            die("poll");
        }
        for (int i = 0; i < 2; i++) {
            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            if (!drain(fds[i].fd, i == 0 ? &out : &err)) {
                close(fds[i].fd);
                fds[i].fd = -1;
                open_fds--;
            }
        }
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    for (char **e = envp; *e; e++)
        free(*e);
    return (cli_result){
        .exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1,
        .out = out.data,
        .err = err.data,
    };
}

void cli_result_free(cli_result *result)
{
    free(result->out);
    free(result->err);
    *result = (cli_result){0};
}
