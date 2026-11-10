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
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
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
    env->home = bs_path_join(BS_PATH_POSIX, env->root, "home");
    env->config_home = bs_path_join(BS_PATH_POSIX, env->home, ".config");
    env->cache_home = bs_path_join(BS_PATH_POSIX, env->home, ".cache");
    env->data_home = bs_path_join(BS_PATH_POSIX, env->home, ".local/share");
    env->state_home = bs_path_join(BS_PATH_POSIX, env->home, ".local/state");
    env->config_path = bs_path_join(BS_PATH_POSIX, env->config_home, "bigscreen/config.toml");
    env->log_path = bs_path_join(BS_PATH_POSIX, env->state_home, "bigscreen/bigscreen.log");
    env->runtime_dir = bs_path_join(BS_PATH_POSIX, env->root, "run");
    mkdirs(env->home);
    mkdirs(env->runtime_dir);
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

static void cli_source_stop(cli_source *source);

void cli_env_free(cli_env *env)
{
    for (int i = 0; i < env->source_count; i++)
        cli_source_stop(env->sources[i]);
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
    free(env->runtime_dir);
    free(env);
}

static void write_file(const char *path, const char *contents, unsigned mode)
{
    char *dir = bs_path_dirname(BS_PATH_POSIX, path);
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
    char *path = bs_path_join(BS_PATH_POSIX, env->root, relpath);
    write_file(path, contents, mode);
    return path;
}

void cli_env_write_config(cli_env *env, const char *toml, unsigned mode) { write_file(env->config_path, toml, mode); }

char *cli_env_mkdir(cli_env *env, const char *relpath)
{
    char *path = bs_path_join(BS_PATH_POSIX, env->root, relpath);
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

/* The env's variables, then `extra` ("NAME=value"; NAME=- leaves NAME
 * out), NULL-terminated; free with free_envp. */
static char **build_envp(const cli_env *env, const char *const *extra)
{
    char *base[] = {
        bs_xasprintf("HOME=%s", env->home),
        bs_xasprintf("XDG_CONFIG_HOME=%s", env->config_home),
        bs_xasprintf("XDG_CACHE_HOME=%s", env->cache_home),
        bs_xasprintf("XDG_DATA_HOME=%s", env->data_home),
        bs_xasprintf("XDG_STATE_HOME=%s", env->state_home),
        bs_xasprintf("XDG_RUNTIME_DIR=%s", env->runtime_dir),
        bs_xstrdup("PATH=/usr/bin:/bin"),
        bs_xstrdup("LC_ALL=C.UTF-8"),
    };
    size_t nbase = sizeof base / sizeof base[0], nextra = 0;
    while (extra && extra[nextra])
        nextra++;
    char **envp = bs_xcalloc(nbase + nextra + 1, sizeof *envp);
    size_t n = 0;
    for (size_t i = 0; i < nbase; i++) {
        bool replaced = false;
        size_t key = strcspn(base[i], "=");
        for (size_t j = 0; j < nextra; j++)
            if (strncmp(extra[j], base[i], key + 1) == 0)
                replaced = true;
        if (replaced)
            free(base[i]);
        else
            envp[n++] = base[i];
    }
    for (size_t j = 0; j < nextra; j++)
        if (strcmp(extra[j] + strcspn(extra[j], "="), "=-") != 0)
            envp[n++] = bs_xstrdup(extra[j]);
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
        die("BIGSCREEN_BIN is not set");
    return bin;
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
    free_envp(envp);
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

/* ---- Background processes ------------------------------------------------ */

struct cli_proc {
    pid_t pid;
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
    p->pid = fork();
    if (p->pid < 0)
        die("fork");
    if (p->pid == 0) {
        int out = open(p->out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int err = open(p->err_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int null = open("/dev/null", O_RDONLY);
        if (out < 0 || err < 0 || null < 0)
            _exit(126);
        dup2(null, STDIN_FILENO);
        dup2(out, STDOUT_FILENO);
        dup2(err, STDERR_FILENO);
        execve(bin, (char *const *)argv, envp);
        _exit(127);
    }
    free_envp(envp);
    return p;
}

pid_t cli_proc_pid(const cli_proc *p) { return p->pid; }

const char *cli_proc_err_path(const cli_proc *p) { return p->err_path; }

void cli_proc_signal(cli_proc *p, int sig) { kill(p->pid, sig); }

cli_result cli_proc_wait(cli_proc *p)
{
    int status = 0;
    while (waitpid(p->pid, &status, 0) < 0 && errno == EINTR) {
    }
    char *out = cli_read_file(p->out_path), *err = cli_read_file(p->err_path);
    cli_result r = {
        .exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1,
        .out = out ? out : bs_xstrdup(""),
        .err = err ? err : bs_xstrdup(""),
    };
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
        nanosleep(&(struct timespec){.tv_nsec = 10 * 1000 * 1000}, NULL);
    }
}

/* ---- Fake Catalog Source ------------------------------------------------ */

struct cli_source {
    pid_t pid;
    char *dir;
    char *routes;
    char *log;
    char *url;
    int route_count;
};

cli_source *cli_source_start(cli_env *env, const char *api_key)
{
    const char *python = getenv("PYTHON3");
    const char *script = getenv("FAKE_SOURCE_PY");
    if (!python || !script)
        die("PYTHON3 and FAKE_SOURCE_PY must be set (meson does this)");
    if (env->source_count == (int)(sizeof env->sources / sizeof *env->sources))
        die("too many fake sources");
    cli_source *s = bs_xcalloc(1, sizeof *s);
    char *rel = bs_xasprintf("source-%d", env->source_count);
    s->dir = bs_path_join(BS_PATH_POSIX, env->root, rel);
    free(rel);
    s->routes = bs_path_join(BS_PATH_POSIX, s->dir, "routes");
    s->log = bs_path_join(BS_PATH_POSIX, s->dir, "requests.log");
    mkdirs(s->routes);
    char *port_file = bs_path_join(BS_PATH_POSIX, s->dir, "port");
    write_file(s->log, "", 0600);

    s->pid = fork();
    if (s->pid < 0)
        die("fork");
    if (s->pid == 0) {
        execl(python, python, "-I", script, "--api-key", api_key, "--routes", s->routes, "--log", s->log,
              "--port-file", port_file, (char *)NULL);
        _exit(127);
    }
    char *port = NULL;
    for (int i = 0; i < 500 && !port; i++) { /* up to 10 s */
        port = cli_read_file(port_file);
        if (!port) {
            int status;
            if (waitpid(s->pid, &status, WNOHANG) == s->pid)
                die("fake_source.py exited");
            nanosleep(&(struct timespec){.tv_nsec = 20 * 1000 * 1000}, NULL);
        }
    }
    if (!port)
        die("fake_source.py didn't start");
    s->url = bs_xasprintf("http://127.0.0.1:%s", port);
    free(port);
    free(port_file);
    env->sources[env->source_count++] = s;
    return s;
}

const char *cli_source_url(const cli_source *source) { return source->url; }

void cli_source_route(cli_source *source, const char *path, int status, const char *body)
{
    char *name = bs_xasprintf("%06d.route", source->route_count++);
    char *file = bs_path_join(BS_PATH_POSIX, source->routes, name);
    char *contents = bs_xasprintf("%s %d\n%s", path, status, body);
    write_file(file, contents, 0600);
    free(contents);
    free(file);
    free(name);
}

void cli_source_route_file(cli_source *source, const char *path, int status, const char *body_file)
{
    FILE *in = fopen(body_file, "rb");
    if (!in) {
        perror(body_file);
        exit(99);
    }
    char *name = bs_xasprintf("%06d.route", source->route_count++);
    char *file = bs_path_join(BS_PATH_POSIX, source->routes, name);
    FILE *out = fopen(file, "wb");
    if (!out) {
        perror(file);
        exit(99);
    }
    fprintf(out, "%s %d\n", path, status);
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0)
        fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    free(file);
    free(name);
}

char *cli_source_requests(const cli_source *source) { return cli_read_file(source->log); }

static void cli_source_stop(cli_source *source)
{
    kill(source->pid, SIGTERM);
    while (waitpid(source->pid, NULL, 0) < 0 && errno == EINTR) {
    }
    free(source->dir);
    free(source->routes);
    free(source->log);
    free(source->url);
    free(source);
}

char *cli_unreachable_url(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof addr;
    if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0 ||
        getsockname(fd, (struct sockaddr *)&addr, &len) != 0)
        die("socket");
    close(fd); /* nothing listens there now */
    return bs_xasprintf("http://127.0.0.1:%d", ntohs(addr.sin_port));
}
