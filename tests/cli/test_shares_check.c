/* The Media Share's folders off the loop thread (src/cli/shares_check.c,
 * XC-2). The check is a stand-in that blocks until the test lets it go,
 * which is the hung share for this seam, and counts how many run at once.
 * Under ASan a startup freed early is a use-after-free in the stand-in
 * (it reads the startup after its wait), and one freed twice or never is
 * reported too. Run once under ThreadSanitizer (-Db_sanitize=thread). */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "cli/shares_check.h"
#include "core/util.h"
#include "ui/mono.h"

/* ---- The stand-in check ------------------------------------------------------- */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static bool hold;        /* checks block until a ticket is given */
static int tickets;      /* checks let go */
static int started;      /* checks that began */
static int running, most_at_once;
static int wakes;
static size_t checked[8]; /* the startups' ids, in the order they were checked */
static int checked_count;

static void reset(bool hung)
{
    pthread_mutex_lock(&lock);
    hold = hung;
    tickets = started = running = most_at_once = wakes = checked_count = 0;
    pthread_mutex_unlock(&lock);
}

static void stand_in(const bs_startup *startup, const bs_fs_port *fs, bs_check_report *out)
{
    (void)fs;
    pthread_mutex_lock(&lock);
    started++;
    if (++running > most_at_once)
        most_at_once = running;
    pthread_cond_broadcast(&changed);
    while (hold && tickets == 0)
        pthread_cond_wait(&changed, &lock);
    if (hold)
        tickets--;
    running--;
    pthread_mutex_unlock(&lock);
    size_t id = startup->shares_at; /* read after the wait: a startup freed meanwhile is caught here */
    pthread_mutex_lock(&lock);
    if (checked_count < 8)
        checked[checked_count++] = id;
    pthread_mutex_unlock(&lock);
    bs_check_report_add(out, BS_CHECK_FAIL, "path_map[1].to", "checked %zu", id);
}

static void wake(void)
{
    pthread_mutex_lock(&lock);
    wakes++;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

static void let_one_go(void)
{
    pthread_mutex_lock(&lock);
    tickets++;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

static void let_all_go(void)
{
    pthread_mutex_lock(&lock);
    hold = false;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
}

/* Waits (5 s at most) until *counter reaches n. */
static bool wait_for(const int *counter, int n)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 5;
    pthread_mutex_lock(&lock);
    int rc = 0;
    while (*counter < n && rc == 0)
        rc = pthread_cond_timedwait(&changed, &lock, &until);
    bool ok = *counter >= n;
    pthread_mutex_unlock(&lock);
    return ok;
}

static int read_int(const int *counter)
{
    pthread_mutex_lock(&lock);
    int v = *counter;
    pthread_mutex_unlock(&lock);
    return v;
}

static bs_startup *new_startup(size_t id)
{
    bs_startup *s = bs_xcalloc(1, sizeof *s);
    s->shares_at = id;
    return s;
}

static bs_shares_check *new_checker(void) { return bs_shares_check_new(NULL, stand_in, wake); }

/* The report holds one line, "checked <id>". */
static void check_report(bs_check_report *r, size_t id)
{
    char want[32];
    snprintf(want, sizeof want, "checked %zu", id);
    CHECK_INT(r->count, 1);
    if (r->count)
        CHECK_STR(r->items[0].message, want);
    bs_check_report_clear(r);
}

/* ---- Tests ---------------------------------------------------------------------- */

static void test_a_fast_share_is_there_by_the_next_take(void)
{
    reset(false);
    bs_shares_check *s = new_checker();
    bs_startup *a = new_startup(1);
    bs_shares_check_start(s, a);
    CHECK(bs_shares_check_pending(s));
    CHECK(wait_for(&wakes, 1));
    bs_check_report r = {0};
    double took = -1;
    CHECK(bs_shares_check_take(s, &r, &took));
    CHECK(took >= 0);
    check_report(&r, 1);
    CHECK(!bs_shares_check_pending(s));
    CHECK(!bs_shares_check_take(s, &r, &took)); /* once */
    CHECK(!bs_shares_check_finish(s, &r, &took));
    bs_startup_free(a);
}

static void test_take_never_waits_for_a_hung_share(void)
{
    reset(true);
    bs_shares_check *s = new_checker();
    bs_startup *a = new_startup(1);
    bs_shares_check_start(s, a);
    CHECK(wait_for(&started, 1));
    bs_check_report r = {0};
    double t0 = bs_mono_ms();
    for (int i = 0; i < 100; i++)
        CHECK(!bs_shares_check_take(s, &r, NULL));
    CHECK(bs_mono_ms() - t0 < 1000);
    CHECK_INT(read_int(&running), 1); /* still blocked */
    CHECK(bs_shares_check_pending(s));
    let_one_go();
    CHECK(wait_for(&wakes, 1));
    CHECK(bs_shares_check_take(s, &r, NULL));
    check_report(&r, 1);
    CHECK(!bs_shares_check_finish(s, &r, NULL));
    bs_startup_free(a);
}

static void test_a_retired_check_is_left_to_finish_and_its_report_dropped(void)
{
    reset(true);
    bs_shares_check *s = new_checker();
    bs_startup *a = new_startup(1), *b = new_startup(2);
    bs_shares_check_start(s, a);
    CHECK(wait_for(&started, 1));
    bs_shares_check_retire(s, a); /* Try again: a is still being read */
    bs_shares_check_start(s, b);
    CHECK_INT(read_int(&started), 1); /* b waits its turn */
    CHECK(bs_shares_check_pending(s));
    let_one_go(); /* a's share answers at last */
    CHECK(wait_for(&wakes, 1));
    bs_check_report r = {0};
    CHECK(!bs_shares_check_take(s, &r, NULL)); /* a's report is dropped, a freed, b's check starts */
    CHECK_INT(r.count, 0);
    CHECK(wait_for(&started, 2));
    let_one_go();
    CHECK(wait_for(&wakes, 2));
    CHECK(bs_shares_check_take(s, &r, NULL));
    check_report(&r, 2);
    CHECK_INT(read_int(&most_at_once), 1);
    CHECK(!bs_shares_check_finish(s, &r, NULL));
    bs_startup_free(b);
}

static void test_only_one_check_runs_at_a_time(void)
{
    reset(true);
    bs_shares_check *s = new_checker();
    bs_startup *st[4];
    for (size_t i = 0; i < 4; i++)
        st[i] = new_startup(i + 1);
    bs_shares_check_start(s, st[0]);
    CHECK(wait_for(&started, 1));
    for (size_t i = 0; i < 3; i++) { /* three Try agains while the first hangs */
        bs_shares_check_retire(s, st[i]);
        bs_shares_check_start(s, st[i + 1]);
    }
    CHECK_INT(read_int(&started), 1);
    let_all_go();
    bs_check_report r = {0};
    bool got = false;
    for (int i = 0; i < 500 && !got; i++) {
        got = bs_shares_check_take(s, &r, NULL);
        if (!got)
            wait_for(&wakes, read_int(&wakes) + 1);
    }
    CHECK(got);
    check_report(&r, 4);
    CHECK_INT(read_int(&most_at_once), 1);
    CHECK_INT(read_int(&checked_count), 2); /* the first, then only the last */
    CHECK_INT(checked[0], 1);
    CHECK_INT(checked[1], 4);
    CHECK(!bs_shares_check_finish(s, &r, NULL));
    bs_startup_free(st[3]);
}

static void test_retiring_a_startup_nobody_is_reading_frees_it_now(void)
{
    reset(false);
    bs_shares_check *s = new_checker();
    bs_shares_check_retire(s, new_startup(1)); /* never checked: freed at once (LSan would say otherwise) */
    bs_startup *a = new_startup(2);
    bs_shares_check_start(s, a);
    CHECK(wait_for(&wakes, 1));
    bs_check_report r = {0};
    CHECK(bs_shares_check_take(s, &r, NULL));
    check_report(&r, 2);
    bs_shares_check_retire(s, a); /* its thread is joined: freed now */
    CHECK(!bs_shares_check_pending(s));
    CHECK(!bs_shares_check_finish(s, &r, NULL));
}

static void test_a_report_nobody_took_goes_with_its_startup(void)
{
    reset(false);
    bs_shares_check *s = new_checker();
    bs_startup *a = new_startup(1);
    bs_shares_check_start(s, a);
    CHECK(wait_for(&wakes, 1));
    bs_shares_check_retire(s, a); /* the report was in, never taken */
    bs_check_report r = {0};
    CHECK(!bs_shares_check_take(s, &r, NULL));
    CHECK(!bs_shares_check_pending(s));
    CHECK(!bs_shares_check_finish(s, &r, NULL));
    CHECK_INT(r.count, 0);
}

static void *let_go_later(void *arg)
{
    (void)arg;
    struct timespec ts = {.tv_nsec = 100 * 1000 * 1000};
    nanosleep(&ts, NULL);
    let_one_go();
    return NULL;
}

static void test_finish_waits_for_the_thread_and_hands_over_the_current_report(void)
{
    reset(true);
    bs_shares_check *s = new_checker();
    bs_startup *a = new_startup(1);
    bs_shares_check_start(s, a);
    CHECK(wait_for(&started, 1));
    pthread_t later;
    CHECK_INT(pthread_create(&later, NULL, let_go_later, NULL), 0);
    double t0 = bs_mono_ms();
    bs_check_report r = {0};
    double took = -1;
    CHECK(bs_shares_check_finish(s, &r, &took));
    CHECK(bs_mono_ms() - t0 >= 50);
    CHECK(took >= 50);
    check_report(&r, 1);
    pthread_join(later, NULL);
    bs_startup_free(a);
}

int main(void)
{
    RUN(test_a_fast_share_is_there_by_the_next_take);
    RUN(test_take_never_waits_for_a_hung_share);
    RUN(test_a_retired_check_is_left_to_finish_and_its_report_dropped);
    RUN(test_only_one_check_runs_at_a_time);
    RUN(test_retiring_a_startup_nobody_is_reading_frees_it_now);
    RUN(test_a_report_nobody_took_goes_with_its_startup);
    RUN(test_finish_waits_for_the_thread_and_hands_over_the_current_report);
    return test_report();
}
