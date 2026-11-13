/* The pad watcher; see pad_watcher.h. Adapted from the render-loop spike's
 * watcher (prototype/render-loop-spike/spike.c). */
#include "ui/pad_watcher.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>

#include "core/log.h"
#include "core/util.h"
#include "ui/ui.h"

#define MAX_PADS 16

typedef struct watched {
    uint32_t id;
    int fd;
    bool dead; /* removed by the loop; the watcher thread closes it */
} watched;

struct bs_pad_watcher {
    int ep, stop_fd, kick_fd, ino;
    pthread_t thread;
    pthread_mutex_t mu;
    watched pads[MAX_PADS];
    int count;
    atomic_bool input, hotplug, quit;
    atomic_bool hotplug_ok; /* inotify on /dev/input, in a running thread */
    atomic_ulong wakeups;
};

/* Only the watcher thread closes a pad's fd, so a read it is about to make
 * can never hit a descriptor number the process has since reused (UL-8). */
static void forget_fd(bs_pad_watcher *w, int fd)
{
    pthread_mutex_lock(&w->mu);
    for (int i = 0; i < w->count; i++)
        if (w->pads[i].fd == fd) {
            w->pads[i] = w->pads[--w->count];
            epoll_ctl(w->ep, EPOLL_CTL_DEL, fd, NULL);
            close(fd);
            break;
        }
    pthread_mutex_unlock(&w->mu);
}

/* The watcher thread, after a poke: closes every pad the loop removed. */
static void reap_dead(bs_pad_watcher *w)
{
    pthread_mutex_lock(&w->mu);
    for (int i = 0; i < w->count;) {
        if (w->pads[i].dead) {
            epoll_ctl(w->ep, EPOLL_CTL_DEL, w->pads[i].fd, NULL);
            close(w->pads[i].fd);
            w->pads[i] = w->pads[--w->count];
        } else {
            i++;
        }
    }
    pthread_mutex_unlock(&w->mu);
}

static bool is_live(bs_pad_watcher *w, int fd)
{
    bool live = false;
    pthread_mutex_lock(&w->mu);
    for (int i = 0; i < w->count; i++)
        if (w->pads[i].fd == fd && !w->pads[i].dead)
            live = true;
    pthread_mutex_unlock(&w->mu);
    return live;
}

static void *run(void *arg)
{
    bs_pad_watcher *w = arg;
    struct epoll_event evs[16];
    while (!atomic_load(&w->quit)) {
        int n = epoll_wait(w->ep, evs, 16, -1);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            BS_LOG_W("ui", "pad watcher: epoll_wait failed (%s); pads now only update while drawing",
                     strerror(errno));
            atomic_store(&w->hotplug_ok, false); /* the loop's backstop poll takes over */
            return NULL;
        }
        atomic_fetch_add(&w->wakeups, 1);
        bool wake = false;
        for (int k = 0; k < n; k++) {
            int fd = evs[k].data.fd;
            if (fd == w->stop_fd)
                return NULL;
            if (fd == w->kick_fd) {
                uint64_t n64;
                if (read(w->kick_fd, &n64, sizeof n64) < 0) {
                }
                reap_dead(w);
                continue;
            }
            if (!is_live(w, fd))
                continue; /* removed, and maybe already closed, since epoll_wait */
            if (fd == w->ino) {
                char buf[4096];
                while (read(w->ino, buf, sizeof buf) > 0) {
                }
                atomic_store(&w->hotplug, true);
                wake = true;
                continue;
            }
            /* Drain the node: SDL reads its own fd; ours only says "now". */
            struct input_event ie[64];
            ssize_t r;
            bool any = false;
            while ((r = read(fd, ie, sizeof ie)) > 0)
                for (size_t j = 0; j < (size_t)r / sizeof ie[0]; j++)
                    if (ie[j].type == EV_KEY || ie[j].type == EV_ABS)
                        any = true;
            if (r < 0 && errno == ENODEV) {
                forget_fd(w, fd); /* unplugged: SDL notices on the next update */
                atomic_store(&w->hotplug, true);
                any = true;
            }
            if (any) {
                atomic_store(&w->input, true);
                wake = true;
            }
        }
        if (wake)
            bs_ui_wake();
    }
    return NULL;
}

bs_pad_watcher *bs_pad_watcher_start(void)
{
    bs_pad_watcher *w = bs_xcalloc(1, sizeof *w);
    pthread_mutex_init(&w->mu, NULL);
    w->ep = epoll_create1(EPOLL_CLOEXEC);
    w->stop_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    w->kick_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    w->ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (w->ep < 0 || w->stop_fd < 0 || w->kick_fd < 0) {
        BS_LOG_W("ui", "pad watcher: no epoll (%s); pads will be polled", strerror(errno));
        goto fail;
    }
    struct epoll_event e = {.events = EPOLLIN, .data.fd = w->stop_fd};
    epoll_ctl(w->ep, EPOLL_CTL_ADD, w->stop_fd, &e);
    e.data.fd = w->kick_fd;
    epoll_ctl(w->ep, EPOLL_CTL_ADD, w->kick_fd, &e);
    if (w->ino >= 0 && inotify_add_watch(w->ino, "/dev/input", IN_CREATE | IN_DELETE | IN_ATTRIB) >= 0) {
        e = (struct epoll_event){.events = EPOLLIN, .data.fd = w->ino};
        atomic_store(&w->hotplug_ok, epoll_ctl(w->ep, EPOLL_CTL_ADD, w->ino, &e) == 0);
    } else {
        BS_LOG_W("ui", "pad watcher: can't watch /dev/input for hot-plug (%s)", strerror(errno));
    }
    if (pthread_create(&w->thread, NULL, run, w) != 0) {
        BS_LOG_W("ui", "pad watcher: no thread; pads will be polled");
        goto fail;
    }
    pthread_setname_np(w->thread, "padwatch");
    return w;
fail:
    if (w->ep >= 0)
        close(w->ep);
    if (w->stop_fd >= 0)
        close(w->stop_fd);
    if (w->kick_fd >= 0)
        close(w->kick_fd);
    if (w->ino >= 0)
        close(w->ino);
    pthread_mutex_destroy(&w->mu);
    free(w);
    return NULL;
}

void bs_pad_watcher_stop(bs_pad_watcher *w)
{
    if (!w)
        return;
    atomic_store(&w->quit, true);
    uint64_t one = 1;
    if (write(w->stop_fd, &one, sizeof one) < 0)
        BS_LOG_W("ui", "pad watcher: couldn't signal the thread to stop");
    pthread_join(w->thread, NULL);
    for (int i = 0; i < w->count; i++)
        close(w->pads[i].fd);
    close(w->ep);
    close(w->stop_fd);
    close(w->kick_fd);
    if (w->ino >= 0)
        close(w->ino);
    pthread_mutex_destroy(&w->mu);
    free(w);
}

bool bs_pad_watcher_add(bs_pad_watcher *w, uint32_t id, const char *path)
{
    if (!w || !path || strncmp(path, "/dev/input/event", 16) != 0)
        return false;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        BS_LOG_W("ui", "pad watcher: can't open %s (%s); polling while that pad is connected", path, strerror(errno));
        return false;
    }
    if (!bs_pad_watcher_add_fd(w, id, fd))
        return false;
    BS_LOG_I("ui", "pad watcher: watching %s for pad %u", path, id);
    return true;
}

bool bs_pad_watcher_add_fd(bs_pad_watcher *w, uint32_t id, int fd)
{
    if (!w || fd < 0)
        return false;
    pthread_mutex_lock(&w->mu);
    bool ok = w->count < MAX_PADS;
    if (ok) {
        w->pads[w->count++] = (watched){id, fd, false};
        struct epoll_event e = {.events = EPOLLIN, .data.fd = fd};
        ok = epoll_ctl(w->ep, EPOLL_CTL_ADD, fd, &e) == 0;
        if (!ok)
            w->count--;
    }
    pthread_mutex_unlock(&w->mu);
    if (!ok) {
        close(fd);
        return false;
    }
    return true;
}

void bs_pad_watcher_remove(bs_pad_watcher *w, uint32_t id)
{
    if (!w)
        return;
    bool marked = false;
    pthread_mutex_lock(&w->mu);
    for (int i = 0; i < w->count; i++)
        if (w->pads[i].id == id && !w->pads[i].dead) {
            w->pads[i].dead = true;
            marked = true;
        }
    pthread_mutex_unlock(&w->mu);
    if (marked) {
        uint64_t one = 1;
        if (write(w->kick_fd, &one, sizeof one) < 0 && errno != EAGAIN)
            BS_LOG_W("ui", "pad watcher: couldn't tell the thread to drop pad %u", id);
    }
}

const char *bs_pad_watcher_unwatched_why(void) { return "has no evdev node to watch (HIDAPI?)"; }

bool bs_pad_watcher_take_input(bs_pad_watcher *w) { return w && atomic_exchange(&w->input, false); }
bool bs_pad_watcher_take_hotplug(bs_pad_watcher *w) { return w && atomic_exchange(&w->hotplug, false); }
bool bs_pad_watcher_hotplug_watched(const bs_pad_watcher *w) { return w && atomic_load(&w->hotplug_ok); }

const double *bs_pad_watcher_recheck_ms(int *count)
{
    static const double delays[] = {500};
    *count = 1;
    return delays;
}
unsigned long bs_pad_watcher_wakeups(const bs_pad_watcher *w) { return w ? atomic_load(&w->wakeups) : 0; }
