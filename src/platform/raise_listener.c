/* The raise listener; see raise_listener.h. */
#include "platform/raise_listener.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

struct bs_raise_listener {
    int fd;
    int stop_pipe[2];
    pthread_t thread;
    pthread_mutex_t lock;
    bool pending;
    char token[BS_RAISE_TOKEN_MAX];
    _Atomic(void (*)(void)) wake;
};

/* Reads one request (until EOF, at most 1 s); true for a "raise". */
static bool read_request(int fd, char token[BS_RAISE_TOKEN_MAX])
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
        if (n < BS_RAISE_TOKEN_MAX) {
            memcpy(token, t, n);
            token[n] = '\0';
        }
    }
    return true;
}

static void *listen_main(void *arg)
{
    bs_raise_listener *l = arg;
    for (;;) {
        struct pollfd fds[2] = {{.fd = l->fd, .events = POLLIN}, {.fd = l->stop_pipe[0], .events = POLLIN}};
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (fds[1].revents)
            break;
        int c = accept4(l->fd, NULL, NULL, SOCK_CLOEXEC);
        if (c < 0)
            continue;
        char token[BS_RAISE_TOKEN_MAX];
        if (read_request(c, token)) {
            pthread_mutex_lock(&l->lock);
            l->pending = true;
            memcpy(l->token, token, sizeof token);
            pthread_mutex_unlock(&l->lock);
            if (write(c, "ok\n", 3) < 0) {
                /* the second launch has gone; nothing to do */
            }
            void (*wake)(void) = atomic_load(&l->wake);
            if (wake)
                wake();
        }
        close(c);
    }
    return NULL;
}

bs_raise_listener *bs_raise_listener_start(int listen_fd)
{
    if (listen_fd < 0)
        return NULL;
    bs_raise_listener *l = calloc(1, sizeof *l);
    if (!l || pipe2(l->stop_pipe, O_CLOEXEC) != 0) {
        free(l);
        close(listen_fd);
        return NULL;
    }
    l->fd = listen_fd;
    pthread_mutex_init(&l->lock, NULL);
    if (pthread_create(&l->thread, NULL, listen_main, l) != 0) {
        close(l->stop_pipe[0]);
        close(l->stop_pipe[1]);
        close(listen_fd);
        pthread_mutex_destroy(&l->lock);
        free(l);
        return NULL;
    }
    return l;
}

void bs_raise_listener_stop(bs_raise_listener *l)
{
    if (!l)
        return;
    if (write(l->stop_pipe[1], "x", 1) < 0) {
        /* a pipe this size can't be full */
    }
    pthread_join(l->thread, NULL);
    close(l->stop_pipe[0]);
    close(l->stop_pipe[1]);
    close(l->fd);
    pthread_mutex_destroy(&l->lock);
    free(l);
}

void bs_raise_listener_set_wake(bs_raise_listener *l, void (*wake)(void))
{
    if (l)
        atomic_store(&l->wake, wake);
}

bool bs_raise_listener_take(bs_raise_listener *l, char token[BS_RAISE_TOKEN_MAX])
{
    if (!l)
        return false;
    pthread_mutex_lock(&l->lock);
    bool pending = l->pending;
    if (pending)
        memcpy(token, l->token, BS_RAISE_TOKEN_MAX);
    l->pending = false;
    pthread_mutex_unlock(&l->lock);
    return pending;
}
