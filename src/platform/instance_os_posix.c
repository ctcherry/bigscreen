/*
 * The single-instance primitives on POSIX; see instance_os.h. Plain POSIX:
 * no SDL, no core.
 *
 *   - The lock is an flock on <runtime dir>/bigscreen.lock. The runtime dir
 *     is $XDG_RUNTIME_DIR, or $XDG_RUNTIME_DIR/app/$FLATPAK_ID inside the
 *     Flatpak (the only part of it two sandboxes of one app share). An
 *     flock lives until every fd of the open file description is closed,
 *     so a forked child holding a copy keeps it.
 *   - Raise requests go over a Unix socket beside it, bigscreen.sock,
 *     opened as soon as the lock is taken (so a forked child inherits it).
 *     A request is
 *
 *         raise\n
 *         token=<xdg-activation token>\n     (optional)
 *
 *     and is answered "ok\n". The listener is a thread that accepts on the
 *     socket and hands each request to its callback.
 *   - Both ends write with send(MSG_NOSIGNAL): a peer that has gone (a
 *     second launch that gave up waiting, an app that closed its socket)
 *     is an EPIPE, never a SIGPIPE, whatever the process's SIGPIPE is.
 */
#include "platform/instance_os.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "osfile/osfile.h"

static int lock_fd = -1;     /* the lock; a forked child holds a copy */
static int listen_fd = -1;   /* the socket a second launch connects to */
static bool own_socket;      /* this process bound the socket's path */
static struct sockaddr_un sock_addr;

static struct {
    bool running;
    int stop_pipe[2];
    pthread_t thread;
    void (*cb)(const char *token);
} listener;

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
void bs_instance_os_say(const char *level, const char *msg)
{
    char stamp[32], log[4096];
    struct timespec ts;
    if (!timespec_get(&ts, TIME_UTC))
        ts = (struct timespec){.tv_sec = time(NULL)};
    time_t now = ts.tv_sec;
    struct tm tm;
    localtime_r(&now, &tm);
    size_t n = strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S", &tm);
    snprintf(stamp + n, sizeof stamp - n, ".%03ld", ts.tv_nsec / 1000000);
    fprintf(stderr, "%s %-5s supervisor: %s\n", stamp, level, msg);
    xdg_dir(log, sizeof log - 16, "XDG_STATE_HOME", ".local/state");
    strcat(log, "/bigscreen.log");
    FILE *f = bs_osfile_open_append(log);
    if (f) {
        fprintf(f, "%s %-5s supervisor: %s\n", stamp, level, msg);
        fclose(f);
    }
}

void bs_instance_os_sleep_ms(int ms)
{
    nanosleep(&(struct timespec){.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000 * 1000}, NULL);
}

/* <runtime dir>/<name>; false if it doesn't fit (a socket's path is short). */
static bool runtime_path(char *out, size_t size, const char *name)
{
    const char *run = getenv("XDG_RUNTIME_DIR"), *app = getenv("FLATPAK_ID");
    int n = app && app[0] ? snprintf(out, size, "%s/app/%s/%s", run, app, name)
                          : snprintf(out, size, "%s/%s", run, name);
    return n > 0 && (size_t)n < size;
}

/* Opens the lock file (once; later tries reuse it). false with note set
 * when there's no lock to be had. */
static bool open_lock(char *note, size_t size)
{
    if (lock_fd >= 0)
        return true;
    char lock[4096];
    const char *run = getenv("XDG_RUNTIME_DIR");
    sock_addr = (struct sockaddr_un){.sun_family = AF_UNIX};
    if (!run || run[0] != '/') {
        snprintf(note, size, "XDG_RUNTIME_DIR isn't set");
        return false;
    }
    if (!runtime_path(lock, sizeof lock, "bigscreen.lock") ||
        !runtime_path(sock_addr.sun_path, sizeof sock_addr.sun_path, "bigscreen.sock")) {
        snprintf(note, size, "XDG_RUNTIME_DIR (%s) is too long a path for a socket", run);
        return false;
    }
    lock_fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lock_fd < 0) {
        snprintf(note, size, "can't open %s (%s)", lock, strerror(errno));
        return false;
    }
    return true;
}

bs_instance_lock bs_instance_os_lock_try(char *note, size_t size)
{
    note[0] = '\0';
    if (!open_lock(note, size))
        return BS_INSTANCE_LOCK_UNAVAILABLE;
    if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0)
        return BS_INSTANCE_LOCK_HELD;
    unlink(sock_addr.sun_path); /* left by a killed run */
    listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd < 0 || bind(listen_fd, (struct sockaddr *)&sock_addr, sizeof sock_addr) != 0 ||
        listen(listen_fd, 4) != 0) {
        snprintf(note, size, "can't listen on %s (%s); a second launch won't raise this one", sock_addr.sun_path,
                 strerror(errno));
        if (listen_fd >= 0)
            close(listen_fd);
        listen_fd = -1;
    }
    own_socket = listen_fd >= 0;
    return BS_INSTANCE_LOCK_ACQUIRED; /* lock_fd stays open (and locked) */
}

void bs_instance_os_lock_release(void)
{
    if (lock_fd >= 0)
        close(lock_fd);
    lock_fd = -1;
}

const char *bs_instance_os_raise_endpoint(void) { return sock_addr.sun_path; }

bs_instance_raise bs_instance_os_raise_send(int timeout_ms)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (const struct sockaddr *)&sock_addr, sizeof sock_addr) != 0) {
        if (fd >= 0)
            close(fd);
        return BS_INSTANCE_RAISE_NO_ANSWER;
    }
    const char *token = getenv("XDG_ACTIVATION_TOKEN");
    bool send_token = token && token[0] && strlen(token) < BS_INSTANCE_TOKEN_MAX && !strchr(token, '\n');
    char msg[300], reply[8];
    int n = snprintf(msg, sizeof msg, "raise\n%s%s%s", send_token ? "token=" : "", send_token ? token : "",
                     send_token ? "\n" : "");
    bool sent = send(fd, msg, (size_t)n, MSG_NOSIGNAL) == n;
    shutdown(fd, SHUT_WR);
    struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    bs_instance_raise r = !sent                               ? BS_INSTANCE_RAISE_NO_ANSWER
                          : read(fd, reply, sizeof reply) > 0 ? BS_INSTANCE_RAISE_ANSWERED
                                                              : BS_INSTANCE_RAISE_UNCONFIRMED;
    close(fd);
    return r;
}

void bs_instance_os_raise_endpoint_remove(void)
{
    if (own_socket)
        unlink(sock_addr.sun_path);
}

/* Reads one request (until EOF, at most 1 s); true for a "raise". */
static bool read_request(int fd, char token[BS_INSTANCE_TOKEN_MAX])
{
    char buf[512];
    size_t len = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &(struct timeval){.tv_sec = 1}, sizeof(struct timeval));
    for (ssize_t n; len < sizeof buf - 1 && (n = read(fd, buf + len, sizeof buf - 1 - len)) != 0;) {
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            break;
        len += (size_t)n;
    }
    buf[len] = '\0';
    if (strncmp(buf, "raise\n", 6) != 0)
        return false;
    token[0] = '\0';
    char *t = strstr(buf, "\ntoken=");
    if (t) {
        t += 7;
        size_t n = strcspn(t, "\n");
        if (n < BS_INSTANCE_TOKEN_MAX) {
            memcpy(token, t, n);
            token[n] = '\0';
        }
    }
    return true;
}

static void *listen_main(void *arg)
{
    for (;;) {
        struct pollfd fds[2] = {{.fd = listen_fd, .events = POLLIN}, {.fd = listener.stop_pipe[0], .events = POLLIN}};
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (fds[1].revents)
            break;
        int c = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
        if (c < 0)
            continue;
        char token[BS_INSTANCE_TOKEN_MAX];
        if (read_request(c, token)) {
            listener.cb(token);
            if (send(c, "ok\n", 3, MSG_NOSIGNAL) < 0) {
                /* the second launch has gone; nothing to do */
            }
        }
        close(c);
    }
    return NULL;
}

bool bs_instance_os_raise_listen_start(void (*cb)(const char *token))
{
    if (listen_fd < 0 || listener.running)
        return listener.running;
    listener.cb = cb;
    if (pipe2(listener.stop_pipe, O_CLOEXEC) != 0) {
        bs_instance_os_raise_listen_stop();
        return false;
    }
    if (pthread_create(&listener.thread, NULL, listen_main, NULL) != 0) {
        close(listener.stop_pipe[0]);
        close(listener.stop_pipe[1]);
        bs_instance_os_raise_listen_stop();
        return false;
    }
    listener.running = true;
    return true;
}

void bs_instance_os_raise_listen_stop(void)
{
    if (listener.running) {
        if (write(listener.stop_pipe[1], "x", 1) < 0) {
            /* a pipe this size can't be full */
        }
        pthread_join(listener.thread, NULL);
        close(listener.stop_pipe[0]);
        close(listener.stop_pipe[1]);
        listener.running = false;
    }
    if (listen_fd >= 0)
        close(listen_fd);
    listen_fd = -1;
}
