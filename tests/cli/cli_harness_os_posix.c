/* cli_harness_os.h on POSIX: fork/exec, pipes and poll, BSD sockets and
 * pthreads. Also cli_harness_posix.h (pids and signals by number). */
#include "cli_harness_os.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cli_harness_posix.h"
#include "core/util.h"

/* ---- Files ---------------------------------------------------------------- */

char *cli_os_make_temp_dir(void)
{
    const char *tmp = getenv("TMPDIR");
    char *root = bs_xasprintf("%s/bigscreen-cli-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(root))
        cli_die("mkdtemp");
    return root;
}

static int unlock_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st;
    (void)ftw;
    if (flag == FTW_D || flag == FTW_DNR)
        chmod(path, 0700); /* tests may have made dirs unwritable */
    return 0;
}

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st;
    (void)flag;
    (void)ftw;
    return remove(path);
}

void cli_os_delete_tree(const char *root)
{
    nftw(root, unlock_entry, 16, FTW_PHYS);
    nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

bool cli_os_mkdir(const char *path) { return mkdir(path, 0700) == 0 || errno == EEXIST; }

void cli_os_chmod(const char *path, unsigned mode) { chmod(path, (mode_t)mode); }

FILE *cli_os_fopen(const char *path, const char *mode) { return fopen(path, mode); }

int cli_os_remove(const char *path) { return remove(path); }

int cli_os_rename(const char *from, const char *to) { return rename(from, to); }

void cli_os_sleep_ms(int ms)
{
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

void cli_os_env_layout(cli_env *env)
{
    env->config_home = bs_path_join(BS_PATH_POSIX, env->home, ".config");
    env->cache_home = bs_path_join(BS_PATH_POSIX, env->home, ".cache");
    env->data_home = bs_path_join(BS_PATH_POSIX, env->home, ".local/share");
    env->state_home = bs_path_join(BS_PATH_POSIX, env->home, ".local/state");
    env->config_path = bs_path_join(BS_PATH_POSIX, env->config_home, "bigscreen/config.toml");
    env->log_path = bs_path_join(BS_PATH_POSIX, env->state_home, "bigscreen/bigscreen.log");
    env->cache_dir = bs_path_join(BS_PATH_POSIX, env->cache_home, "bigscreen");
    env->shown_config = bs_xstrdup("~/.config/bigscreen/config.toml");
    env->shown_cache = bs_xstrdup("~/.cache/bigscreen");
    env->shown_data = bs_xstrdup("~/.local/share/bigscreen");
    env->shown_state = bs_xstrdup("~/.local/state/bigscreen");
}

char **cli_os_base_env(const cli_env *env)
{
    char *vars[] = {
        bs_xasprintf("HOME=%s", env->home),
        bs_xasprintf("XDG_CONFIG_HOME=%s", env->config_home),
        bs_xasprintf("XDG_CACHE_HOME=%s", env->cache_home),
        bs_xasprintf("XDG_DATA_HOME=%s", env->data_home),
        bs_xasprintf("XDG_STATE_HOME=%s", env->state_home),
        bs_xasprintf("XDG_RUNTIME_DIR=%s", env->runtime_dir),
        bs_xstrdup("PATH=/usr/bin:/bin"),
        bs_xstrdup("LC_ALL=C.UTF-8"),
    };
    /* The sanitizers' settings go through: check.sh's asan stage turns on
     * detect_invalid_pointer_pairs there (ticket 182), and a child without
     * it would skip the pointer-pair check (Codex R3U-2). extra_env can
     * still replace them: a later entry wins in build_envp. */
    static const char *const passed[] = {"ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS"};
    size_t n = sizeof vars / sizeof vars[0];
    char **out = bs_xcalloc(n + sizeof passed / sizeof passed[0] + 1, sizeof *out);
    memcpy(out, vars, sizeof vars);
    for (size_t i = 0; i < sizeof passed / sizeof passed[0]; i++) {
        const char *value = getenv(passed[i]);
        if (value)
            out[n++] = bs_xasprintf("%s=%s", passed[i], value);
    }
    return out;
}

char *cli_os_display_path(const char *path) { return bs_xstrdup(path); }

bs_path_style cli_os_path_style(void) { return BS_PATH_POSIX; }

/* ---- Processes ------------------------------------------------------------ */

struct cli_os_proc {
    pid_t pid;
    bool reaped;
    int out_fd; /* the pipes' read ends, or -1 */
    int err_fd;
};

/* Opens `path` for the child's output, or makes a pipe; *parent_end is the
 * read end (-1 for a file). O_CLOEXEC everywhere: dup2 in the child clears
 * it on fds 0-2 only, so the child inherits nothing else. */
static int output_fd(const char *path, int *parent_end)
{
    if (path) {
        *parent_end = -1;
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd < 0)
            cli_die(path);
        return fd;
    }
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0)
        cli_die("pipe");
    *parent_end = fds[0];
    return fds[1];
}

static void (*child_setup)(void);

void cli_set_child_setup(void (*setup)(void)) { child_setup = setup; }

cli_os_proc *cli_os_spawn(const cli_os_spawn_args *args)
{
    cli_os_proc *p = bs_xcalloc(1, sizeof *p);
    int out = output_fd(args->out_path, &p->out_fd);
    int err = output_fd(args->err_path, &p->err_fd);
    int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (null < 0)
        cli_die("/dev/null");
    p->pid = fork();
    if (p->pid < 0)
        cli_die("fork");
    if (p->pid == 0) {
        dup2(null, STDIN_FILENO);
        dup2(out, STDOUT_FILENO);
        dup2(err, STDERR_FILENO);
        if (child_setup)
            child_setup();
        execve(args->bin, (char *const *)args->argv, args->envp);
        _exit(127);
    }
    close(out);
    close(err);
    close(null);
    return p;
}

typedef struct capture {
    char *data;
    size_t len, cap;
} capture;

/* Reads what's there; false at EOF or on an error. */
static bool drain(int fd, capture *c)
{
    if (c->cap - c->len < 4097)
        c->data = bs_xrealloc(c->data, c->cap *= 2);
    ssize_t n = read(fd, c->data + c->len, c->cap - c->len - 1);
    if (n > 0) {
        c->len += (size_t)n;
        c->data[c->len] = '\0';
        return true;
    }
    return n < 0 && errno == EINTR;
}

void cli_os_proc_read_all(cli_os_proc *p, char **out, char **err)
{
    capture caps[2] = {{.data = bs_xcalloc(1, 8192), .cap = 8192}, {.data = bs_xcalloc(1, 8192), .cap = 8192}};
    struct pollfd fds[2] = {{.fd = p->out_fd, .events = POLLIN}, {.fd = p->err_fd, .events = POLLIN}};
    int open_fds = (p->out_fd >= 0) + (p->err_fd >= 0);
    while (open_fds > 0) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            cli_die("poll");
        }
        for (int i = 0; i < 2; i++) {
            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            if (!drain(fds[i].fd, &caps[i])) {
                close(fds[i].fd);
                fds[i].fd = -1;
                open_fds--;
            }
        }
    }
    p->out_fd = p->err_fd = -1;
    *out = caps[0].data;
    *err = caps[1].data;
}

bool cli_os_proc_wait(cli_os_proc *p, int timeout_ms, int *exit_code)
{
    int status = 0;
    for (int waited = 0;; waited += 5) {
        pid_t got = waitpid(p->pid, &status, timeout_ms < 0 ? 0 : WNOHANG);
        if (got == p->pid)
            break;
        if (got < 0 && errno != EINTR)
            cli_die("waitpid");
        if (got == 0) {
            if (waited >= timeout_ms)
                return false;
            cli_os_sleep_ms(5);
        }
    }
    p->reaped = true;
    *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return true;
}

void cli_os_proc_close(cli_os_proc *p) { kill(p->pid, SIGTERM); }

void cli_os_proc_terminate(cli_os_proc *p) { kill(p->pid, SIGKILL); }

void cli_os_proc_free(cli_os_proc *p)
{
    if (!p->reaped) {
        int code;
        kill(p->pid, SIGKILL);
        cli_os_proc_wait(p, -1, &code);
    }
    if (p->out_fd >= 0)
        close(p->out_fd);
    if (p->err_fd >= 0)
        close(p->err_fd);
    free(p);
}

pid_t cli_proc_pid(const cli_proc *p) { return cli_proc_os(p)->pid; }

void cli_proc_signal(cli_proc *p, int sig) { kill(cli_proc_os(p)->pid, sig); }

/* ---- Sockets and threads -------------------------------------------------- */

static struct sockaddr_in loopback(int port)
{
    return (struct sockaddr_in){
        .sin_family = AF_INET,
        .sin_port = htons((uint16_t)port),
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
    };
}

static int bound_socket(int *port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in addr = loopback(0);
    socklen_t len = sizeof addr;
    if (fd < 0 || bind(fd, (struct sockaddr *)&addr, sizeof addr) != 0 ||
        getsockname(fd, (struct sockaddr *)&addr, &len) != 0)
        cli_die("socket");
    *port = ntohs(addr.sin_port);
    return fd;
}

cli_sock cli_os_listen(int *port)
{
    int fd = bound_socket(port);
    if (listen(fd, 64) != 0)
        cli_die("listen");
    return fd;
}

cli_sock cli_os_accept(cli_sock listener, int timeout_ms)
{
    int fd;
    while ((fd = accept4((int)listener, NULL, NULL, SOCK_CLOEXEC)) < 0)
        if (errno != EINTR && errno != ECONNABORTED)
            return CLI_SOCK_NONE;
    struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    return fd;
}

cli_sock cli_os_connect(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in addr = loopback(port);
    if (fd < 0)
        return CLI_SOCK_NONE;
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return CLI_SOCK_NONE;
    }
    return fd;
}

long cli_os_recv(cli_sock s, void *buf, long len)
{
    ssize_t n;
    while ((n = recv((int)s, buf, (size_t)len, 0)) < 0 && errno == EINTR) {
    }
    return (long)n;
}

long cli_os_send(cli_sock s, const void *buf, long len)
{
    ssize_t n;
    /* MSG_NOSIGNAL: a client gone early is an error here, not a SIGPIPE
     * that kills the test. */
    while ((n = send((int)s, buf, (size_t)len, MSG_NOSIGNAL)) < 0 && errno == EINTR) {
    }
    return (long)n;
}

void cli_os_shutdown_send(cli_sock s) { shutdown((int)s, SHUT_WR); }

void cli_os_close(cli_sock s) { close((int)s); }

int cli_os_free_port(void)
{
    int port;
    /* Bound and left open, never listening, for the test's life: a connect
     * is refused, and no other test process can take the port meanwhile. */
    (void)bound_socket(&port);
    return port;
}

struct cli_os_thread {
    pthread_t id;
    void (*fn)(void *);
    void *arg;
};

static void *thread_main(void *arg)
{
    cli_os_thread *t = arg;
    t->fn(t->arg);
    return NULL;
}

cli_os_thread *cli_os_thread_start(void (*fn)(void *), void *arg)
{
    cli_os_thread *t = bs_xcalloc(1, sizeof *t);
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&t->id, NULL, thread_main, t) != 0)
        cli_die("pthread_create");
    return t;
}

void cli_os_thread_join(cli_os_thread *t)
{
    pthread_join(t->id, NULL);
    free(t);
}
