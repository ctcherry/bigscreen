/* When a stopped mpv counts as stuck (src/ui/mpv_stop.c), driven by a
 * scripted event queue and a fake clock. */
#include "../test.h"
#include "ui/mpv_stop.h"

#include <stdint.h>

#define S 1000000000LL /* one second in ns */
#define MS 1000000LL

/* A scripted queue: each event becomes readable at its time; `flood`
 * makes an OTHER event readable at every read once the script is used up.
 * Reading takes `cost` of clock time. */
typedef struct script {
    int64_t now;
    struct {
        int64_t at;
        bs_mpv_stop_event ev;
    } items[8];
    int count, next;
    bool flood;
    int64_t cost;
    int reads;
} script;

static bs_mpv_stop_event script_next(void *self, double timeout_s)
{
    script *q = self;
    q->reads++;
    q->now += q->cost;
    if (q->next < q->count) {
        int64_t at = q->items[q->next].at;
        if (at <= q->now)
            return q->items[q->next++].ev;
        int64_t wait = (int64_t)(timeout_s * 1e9);
        if (at <= q->now + wait) {
            q->now = at;
            return q->items[q->next++].ev;
        }
        q->now += wait;
        return BS_MPV_STOP_EV_NONE;
    }
    if (q->flood)
        return BS_MPV_STOP_EV_OTHER;
    q->now += (int64_t)(timeout_s * 1e9);
    return BS_MPV_STOP_EV_NONE;
}

static int64_t script_now(void *self) { return ((script *)self)->now; }

static bs_mpv_stop_wait_result wait_on(bs_mpv_stop *s, script *q)
{
    bs_mpv_stop_queue queue = {.self = q, .next = script_next, .now_ns = script_now};
    return bs_mpv_stop_wait(s, &queue);
}

static void add(script *q, int64_t at, bs_mpv_stop_event ev)
{
    q->items[q->count].at = at;
    q->items[q->count].ev = ev;
    q->count++;
}

static void test_end_file_queued_past_the_limit_is_not_stuck(void)
{
    /* The loop looked at the queue for 3 s after the stop; END_FILE came
     * just after its last look, and detach starts past the limit. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    bs_mpv_stop_looked(&s, 3 * S);
    script q = {.now = 3 * S + 100 * MS};
    add(&q, 3 * S + 50 * MS, BS_MPV_STOP_EV_OTHER); /* a log line first */
    add(&q, 3 * S + 60 * MS, BS_MPV_STOP_EV_END_FILE);
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(!r.stuck);
    CHECK(!s.stopping);
    CHECK_INT(r.events, 2);
    CHECK_INT(r.listened_ns, 0); /* read at once, no waiting */
}

static void test_an_empty_queue_past_the_limit_is_stuck(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    bs_mpv_stop_looked(&s, 3 * S);
    script q = {.now = 3 * S + 100 * MS};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(s.stopping); /* until the caller abandons it */
    CHECK_INT(r.events, 0);
    CHECK_INT(q.reads, 1);
}

static void test_a_flood_past_the_limit_is_capped(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    bs_mpv_stop_looked(&s, 3 * S);
    script q = {.now = 3 * S, .flood = true};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK_INT(r.events, BS_MPV_STOP_LATE_EVENTS + 1);
}

static void test_end_file_within_the_limit_ends_the_wait(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    script q = {.now = 10 * MS};
    add(&q, 120 * MS, BS_MPV_STOP_EV_END_FILE);
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(!r.stuck);
    CHECK_INT(r.listened_ns, 110 * MS);
    CHECK_INT(q.reads, 2); /* a 0.1 s poll, then the END_FILE */
}

static void test_a_silent_stop_is_stuck_after_the_limit(void)
{
    /* Stopped just before the wait (the Linux quit): 2 s, then stuck. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    script q = {.now = 10 * MS};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK_INT(r.listened_ns, BS_MPV_STOP_STUCK_NS);
}

static void test_time_nobody_read_the_queue_doesnt_count(void)
{
    /* winbox's quit: the stop, then a synchronous display restore and
     * the teardown, 2.5 s with nobody reading mpv's events, then detach.
     * END_FILE comes 0.8 s into the wait (a slow but healthy stop): before
     * this rule the stop was judged at once on an empty queue. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    bs_mpv_stop_looked(&s, -5 * MS); /* the last drain was before the stop */
    script q = {.now = 2500 * MS};
    add(&q, 3300 * MS, BS_MPV_STOP_EV_END_FILE);
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(!r.stuck);
    CHECK_INT(r.listened_ns, 800 * MS);
}

static void test_the_wait_credits_time_already_observed(void)
{
    /* The loop drained for 1.5 s after the stop: 0.5 s more at quit. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    bs_mpv_stop_looked(&s, 1500 * MS);
    script q = {.now = 1600 * MS};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK_INT(r.listened_ns, 500 * MS);
}

static void test_nothing_to_wait_for(void)
{
    bs_mpv_stop s = {0};
    script q = {.now = 5 * S};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(!r.stuck);
    CHECK_INT(q.reads, 0);
}

static void test_the_probe_ends_a_stop_with_no_file(void)
{
    /* A stop sent while mpv had no file: no END_FILE ever comes. */
    bs_mpv_stop s = {0};
    uint64_t probe = bs_mpv_stop_sent(&s, 0);
    CHECK(probe != 0);
    CHECK(!bs_mpv_stop_probe_answer(&s, probe, false)); /* a path: a file is ending */
    CHECK(s.stopping);
    CHECK(bs_mpv_stop_probe_answer(&s, probe, true));
    CHECK(!s.stopping);
    CHECK(!bs_mpv_stop_stuck(&s, 10 * S)); /* the next load keeps this mpv */
}

static void test_a_stale_probe_answer_changes_nothing(void)
{
    /* stop (mpv had no file), load, stop again before the first answer is
     * read: the first answer predates the load. */
    bs_mpv_stop s = {0};
    uint64_t first = bs_mpv_stop_sent(&s, 0);
    uint64_t second = bs_mpv_stop_sent(&s, 100 * MS);
    CHECK(second != first);
    CHECK_INT(s.stop_ns, 0); /* the limit counts from the first unanswered stop */
    CHECK(!bs_mpv_stop_probe_answer(&s, first, true));
    CHECK(s.stopping);
    CHECK(bs_mpv_stop_stuck(&s, 2100 * MS));
}

static void test_the_probe_ends_the_wait(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 0);
    script q = {.now = 0};
    add(&q, 5 * MS, BS_MPV_STOP_EV_NO_FILE);
    CHECK(!wait_on(&s, &q).stuck);
}

static void test_stuck_at_a_new_load(void)
{
    bs_mpv_stop s = {0};
    CHECK(!bs_mpv_stop_stuck(&s, 100 * S));
    bs_mpv_stop_sent(&s, S);
    CHECK(!bs_mpv_stop_stuck(&s, 3 * S));
    CHECK(bs_mpv_stop_stuck(&s, 3 * S + 1));
    bs_mpv_stop_end_file(&s);
    CHECK(!bs_mpv_stop_stuck(&s, 10 * S));
}

static void test_a_second_detach_is_a_no_op_and_the_summary_comes_once(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_attach(&s);
    bs_mpv_stop_sent(&s, 0);
    script q = {.now = 0};
    CHECK(bs_mpv_stop_detach(&s));
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    bs_mpv_stop_abandoned(&s, q.now, "at quit", &r);
    CHECK(!s.stopping);
    char line[512];
    CHECK(bs_mpv_stop_summary(&s, q.now, line, sizeof line));
    CHECK_STR(line, "1 mpv instance(s) stuck on the Media Share are left to the process exit: #1 left at quit, "
                    "2.0 s after its stop, 2.0 s of it read at quit (0 events, no end of file)");
    /* The Player's destroy detaches again 170 ms later: nothing. */
    CHECK(!bs_mpv_stop_detach(&s));
    CHECK(!bs_mpv_stop_summary(&s, q.now + 170 * MS, line, sizeof line));
    /* A new window: detach runs again. */
    bs_mpv_stop_attach(&s);
    CHECK(bs_mpv_stop_detach(&s));
}

static void test_the_summary_says_which_abandons(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 10 * S);
    bs_mpv_stop_abandoned(&s, 13 * S, "at a new load", NULL);
    bs_mpv_stop_sent(&s, 40 * S);
    bs_mpv_stop_abandoned(&s, 42500 * MS, "at quit",
                          &(bs_mpv_stop_wait_result){.stuck = true, .listened_ns = 2 * S, .events = 7});
    char line[512];
    CHECK(bs_mpv_stop_summary(&s, 42500 * MS, line, sizeof line));
    CHECK_STR(line, "2 mpv instance(s) stuck on the Media Share are left to the process exit: #1 left at a new load "
                    "29.5 s ago, 3.0 s after its stop; #2 left at quit, 2.5 s after its stop, 2.0 s of it read at "
                    "quit (7 events, no end of file)");
}

static void test_no_abandons_no_summary(void)
{
    bs_mpv_stop s = {0};
    char line[64];
    CHECK(!bs_mpv_stop_summary(&s, 0, line, sizeof line));
}

static void test_many_abandons_are_counted(void)
{
    bs_mpv_stop s = {0};
    for (int i = 0; i < BS_MPV_STOP_RECORDS + 2; i++) {
        bs_mpv_stop_sent(&s, i * 10 * S);
        bs_mpv_stop_abandoned(&s, i * 10 * S + 3 * S, "at a new load", NULL);
    }
    char line[1024];
    CHECK(bs_mpv_stop_summary(&s, 100 * S, line, sizeof line));
    CHECK_CONTAINS(line, "6 mpv instance(s)");
    CHECK_CONTAINS(line, "#4 left");
    CHECK_CONTAINS(line, " and 2 more");
    char tiny[16];
    bs_mpv_stop_sent(&s, 200 * S);
    bs_mpv_stop_abandoned(&s, 203 * S, "at quit", NULL);
    CHECK(bs_mpv_stop_summary(&s, 203 * S, tiny, sizeof tiny)); /* cut short, never overrun */
    CHECK_INT(strlen(tiny), sizeof tiny - 1);
}

int main(void)
{
    RUN(test_end_file_queued_past_the_limit_is_not_stuck);
    RUN(test_an_empty_queue_past_the_limit_is_stuck);
    RUN(test_a_flood_past_the_limit_is_capped);
    RUN(test_end_file_within_the_limit_ends_the_wait);
    RUN(test_a_silent_stop_is_stuck_after_the_limit);
    RUN(test_time_nobody_read_the_queue_doesnt_count);
    RUN(test_the_wait_credits_time_already_observed);
    RUN(test_nothing_to_wait_for);
    RUN(test_the_probe_ends_a_stop_with_no_file);
    RUN(test_a_stale_probe_answer_changes_nothing);
    RUN(test_the_probe_ends_the_wait);
    RUN(test_stuck_at_a_new_load);
    RUN(test_a_second_detach_is_a_no_op_and_the_summary_comes_once);
    RUN(test_the_summary_says_which_abandons);
    RUN(test_no_abandons_no_summary);
    RUN(test_many_abandons_are_counted);
    return test_report();
}
