/* The pad watcher's thread safety (src/ui/pad_watcher_linux.c, UL-8): pads
 * are removed while events arrive, with pipes standing in for evdev nodes
 * (bs_pad_watcher_add_fd). Run under ThreadSanitizer (-Db_sanitize=thread)
 * for the data-race half; the canary below catches the reused-fd half. */
#include "../test.h"

#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <unistd.h>

#include "ui/pad_watcher.h"
#include "ui/ui.h"

static atomic_int wakes;
void bs_ui_wake(unsigned reasons)
{
    (void)reasons;
    atomic_fetch_add(&wakes, 1);
}

static void make_pipe(int p[2])
{
    int rc = pipe2(p, O_NONBLOCK | O_CLOEXEC);
    CHECK(rc == 0);
}

typedef struct {
    int fd;
    atomic_bool stop;
} feeder;

static void *feed(void *arg)
{
    feeder *f = arg;
    struct input_event junk = {.type = EV_KEY, .code = 1, .value = 1};
    while (!atomic_load(&f->stop))
        if (write(f->fd, &junk, sizeof junk) < 0)
            usleep(50);
    return NULL;
}

/* Pads come and go on the "loop" thread while a writer keeps the current
 * pad's pipe busy. After each remove a canary pipe is opened (the kernel
 * hands out the lowest free numbers, so with the old close-on-the-loop-thread
 * it took the removed pad's number) and must keep its byte: the watcher must
 * never drain a descriptor it no longer owns. */
static void test_removing_pads_while_events_arrive(void)
{
    bs_pad_watcher *w = bs_pad_watcher_start();
    CHECK(w != NULL);
    if (!w)
        return;
    int lost = 0;
    for (int round = 0; round < 400; round++) {
        int p[2];
        make_pipe(p);
        CHECK(bs_pad_watcher_add_fd(w, 100 + (uint32_t)round, p[0]));
        feeder f = {.fd = p[1]};
        pthread_t t;
        pthread_create(&t, NULL, feed, &f);
        usleep(round % 5 * 100);
        bs_pad_watcher_remove(w, 100 + (uint32_t)round);
        int c[2];
        make_pipe(c);
        char b = 'x';
        CHECK(write(c[1], &b, 1) == 1);
        usleep(200); /* the watcher thread's chance to misread it */
        char got = 0;
        if (read(c[0], &got, 1) != 1)
            lost++;
        atomic_store(&f.stop, true);
        pthread_join(t, NULL);
        close(p[1]);
        close(c[0]);
        close(c[1]);
    }
    CHECK(lost == 0);
    CHECK(atomic_load(&wakes) > 0);
    bs_pad_watcher_stop(w);
}

static void test_a_removed_pad_is_closed_by_the_watcher_and_its_slot_reused(void)
{
    bs_pad_watcher *w = bs_pad_watcher_start();
    CHECK(w != NULL);
    if (!w)
        return;
    for (int i = 0; i < 64; i++) { /* more than MAX_PADS adds in all */
        int p[2];
        make_pipe(p);
        CHECK(bs_pad_watcher_add_fd(w, 7, p[0]));
        bs_pad_watcher_remove(w, 7);
        bs_pad_watcher_remove(w, 7); /* twice is harmless */
        close(p[1]);
        for (int spin = 0; spin < 1000 && fcntl(p[0], F_GETFD) >= 0; spin++)
            usleep(100);
        CHECK(fcntl(p[0], F_GETFD) < 0); /* the thread closed it */
    }
    bs_pad_watcher_stop(w);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN); /* the feeder writes to pipes whose reader is gone */
    RUN(test_removing_pads_while_events_arrive);
    RUN(test_a_removed_pad_is_closed_by_the_watcher_and_its_slot_reused);
    return test_report();
}
