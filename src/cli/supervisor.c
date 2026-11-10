/* The Supervisor; see supervisor.h. libc and the display library only. */
#include "cli/supervisor.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "display/backstop.h"
#include "display/display_os.h"
#include "display/marker.h"
#include "osfile/osfile.h"

static volatile sig_atomic_t child_pid;
static int listen_fd = -1;
static int lock_fd = -1;   /* the single-instance lock; the child holds a copy */
static int closing_r = -1; /* the supervisor's end of the "closing" pipe */
static int closing_w = -1; /* the app's end */

int bs_supervisor_listen_fd(void) { return listen_fd; }

void bs_supervisor_closing(void)
{
    /* The raise listener has been stopped (it closed listen_fd's copy) by now. */
    if (lock_fd >= 0)
        close(lock_fd);
    lock_fd = -1;
    listen_fd = -1;
    if (closing_w >= 0) {
        if (write(closing_w, "closing\n", 8) < 0) {
            /* the supervisor is gone; nobody to tell */
        }
        close(closing_w);
    }
    closing_w = -1;
}

bool bs_supervisor_is_launch(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc && argv[i + 1][0])
            i++;
        else if (strncmp(argv[i], "--config=", 9) != 0 || !argv[i][9])
            return false;
    }
    return true;
}

/* $<var>/bigscreen, else $HOME/<fallback>/bigscreen (as core/paths.c). */
static void xdg_dir(char *out, size_t size, const char *var, const char *fallback)
{
    const char *v = getenv(var), *home = getenv("HOME");
    if (v && v[0] == '/')
        snprintf(out, size, "%s/bigscreen", v);
    else
        snprintf(out, size, "%s/%s/bigscreen", home && home[0] == '/' ? home : "/nonexistent", fallback);
}

/* One line to stderr and, if its folder exists, the log, as log_sink.c. */
static void say(const char *level, const char *fmt, ...)
{
    char msg[512], stamp[32], log[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S", &tm);
    fprintf(stderr, "%s %-5s supervisor: %s\n", stamp, level, msg);
    xdg_dir(log, sizeof log - 16, "XDG_STATE_HOME", ".local/state");
    strcat(log, "/bigscreen.log");
    FILE *f = bs_osfile_open_append(log);
    if (f) {
        fprintf(f, "%s %-5s supervisor: %s\n", stamp, level, msg);
        fclose(f);
    }
}

/* <runtime dir>/<name>; false if it doesn't fit (a socket's path is short). */
static bool runtime_path(char *out, size_t size, const char *name)
{
    const char *run = getenv("XDG_RUNTIME_DIR"), *app = getenv("FLATPAK_ID");
    int n = app && app[0] ? snprintf(out, size, "%s/app/%s/%s", run, app, name)
                          : snprintf(out, size, "%s/%s", run, name);
    return n > 0 && (size_t)n < size;
}

/* A second launch: ask the running app to raise its window. */
static bool ask_to_raise(const struct sockaddr_un *addr)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (const struct sockaddr *)addr, sizeof *addr) != 0) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    const char *token = getenv("XDG_ACTIVATION_TOKEN");
    bool send_token = token && token[0] && strlen(token) < 256 && !strchr(token, '\n');
    char msg[300], reply[8];
    int n = snprintf(msg, sizeof msg, "raise\n%s%s%s", send_token ? "token=" : "", send_token ? token : "",
                     send_token ? "\n" : "");
    bool sent = write(fd, msg, (size_t)n) == n;
    shutdown(fd, SHUT_WR);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){.tv_sec = 2}, sizeof(struct timeval));
    if (sent && read(fd, reply, sizeof reply) <= 0)
        say("warn", "bigscreen is running but didn't confirm the raise");
    close(fd);
    return sent;
}

/* Takes the lock and opens the socket; or hands off to the running app. */
static int take_instance(struct sockaddr_un *sock)
{
    char lock[4096];
    const char *run = getenv("XDG_RUNTIME_DIR");
    *sock = (struct sockaddr_un){.sun_family = AF_UNIX};
    if (!run || run[0] != '/') {
        say("warn", "XDG_RUNTIME_DIR isn't set; running without the single-instance lock");
        return -1;
    }
    if (!runtime_path(lock, sizeof lock, "bigscreen.lock") ||
        !runtime_path(sock->sun_path, sizeof sock->sun_path, "bigscreen.sock")) {
        say("warn", "XDG_RUNTIME_DIR (%s) is too long a path for a socket; running without the single-instance "
            "lock", run);
        return -1;
    }
    int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        say("warn", "can't open %s (%s); running without the single-instance lock", lock, strerror(errno));
        return -1;
    }
    for (int waited = 0; flock(fd, LOCK_EX | LOCK_NB) != 0; waited += 50) {
        if (ask_to_raise(sock)) {
            say("info", "bigscreen is already running; asked it to come to the front");
            return 0;
        }
        if (waited >= BS_SUPERVISOR_LOCK_WAIT_MS) {
            say("error", "bigscreen is already running but doesn't answer on %s", sock->sun_path);
            return 1;
        }
        nanosleep(&(struct timespec){.tv_nsec = 50 * 1000 * 1000}, NULL);
    }
    lock_fd = fd;
    unlink(sock->sun_path); /* left by a killed run */
    listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd < 0 || bind(listen_fd, (struct sockaddr *)sock, sizeof *sock) != 0 || listen(listen_fd, 4) != 0) {
        say("warn", "can't listen on %s (%s); a second launch won't raise this one", sock->sun_path, strerror(errno));
        if (listen_fd >= 0)
            close(listen_fd);
        listen_fd = -1;
    }
    return -1; /* fd stays open (and locked) for the life of the process */
}

static void forward(int sig)
{
    if (child_pid > 0)
        kill(child_pid, sig);
}

static void restore_leftover_mode(void)
{
    char cache[4096], detail[256], *error = NULL;
    xdg_dir(cache, sizeof cache, "XDG_CACHE_HOME", ".cache");
    char *marker = bs_display_marker_path(cache);
    struct stat st;
    if (stat(marker, &st) == 0) {
        bs_display_answers answers = {0};
        bs_display_os *os = bs_display_os_open(&answers, &error);
        bs_display_restore r = bs_display_restore_marker(os, &answers, marker, BS_SUPERVISOR_RESTORE_TIMEOUT_MS,
                                                         detail, sizeof detail);
        say(r == BS_DISPLAY_RESTORE_FAILED ? "warn" : "info", "after the app exited: %s%s%s", detail,
            error ? "; " : "", error ? error : "");
        bs_display_os_close(os);
        free(error);
    }
    free(marker);
}

int bs_supervisor_launch(void)
{
    struct sockaddr_un sock;
    int rc = take_instance(&sock);
    if (rc >= 0)
        return rc;
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) == 0) {
        closing_r = pipefd[0];
        closing_w = pipefd[1];
    }
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGHUP);
    sigprocmask(SIG_BLOCK, &block, &old);
    pid_t pid = fork();
    if (pid <= 0) { /* the child, or no fork: carry on into the app unsupervised */
        if (pid < 0)
            say("warn", "can't start the supervisor (%s); running without it", strerror(errno));
        sigprocmask(SIG_SETMASK, &old, NULL);
        if (closing_r >= 0)
            close(closing_r);
        closing_r = -1;
        if (pid < 0 && closing_w >= 0)
            close(closing_w), closing_w = -1;
        return -1;
    }
    bool own_socket = listen_fd >= 0;
    if (own_socket)
        close(listen_fd); /* the child's now: a dead child refuses connections */
    listen_fd = -1;
    child_pid = pid;
    if (closing_w >= 0)
        close(closing_w);
    closing_w = -1;
    struct sigaction sa = {.sa_handler = forward};
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigprocmask(SIG_SETMASK, &old, NULL);

    /* "closing": the app has saved and put the display back and let go of
     * its copies of the lock and socket (ADR 0006's amendment). Put back any
     * leftover mode, remove the socket and drop the lock while we still
     * hold it, so a new launch starts fresh; then carry on waiting for the
     * (maybe kernel-blocked) child. EOF without "closing" is the child
     * having exited or crashed: nothing to do early. */
    bool released = false;
    char word[16];
    while (closing_r >= 0) {
        struct pollfd pfd = {.fd = closing_r, .events = POLLIN};
        if (poll(&pfd, 1, -1) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        ssize_t n = read(closing_r, word, sizeof word);
        if (n < 0 && errno == EINTR)
            continue;
        if (n > 0) {
            restore_leftover_mode();
            if (own_socket)
                unlink(sock.sun_path);
            if (lock_fd >= 0)
                close(lock_fd);
            lock_fd = -1;
            released = true;
        }
        break;
    }
    if (closing_r >= 0)
        close(closing_r);
    closing_r = -1;

    /* Wait without reaping, so the pid can't be reused while forward()
     * may still signal it. */
    siginfo_t info;
    while (waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT) != 0 && errno == EINTR) {
    }
    child_pid = 0;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    rc = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    if (WIFSIGNALED(status))
        say("warn", "the app was killed by signal %d", WTERMSIG(status));
    if (!released) { /* after a release, a new instance may own the marker and the socket */
        restore_leftover_mode();
        if (own_socket)
            unlink(sock.sun_path); /* still under the lock, so still ours */
    }
    return rc;
}
