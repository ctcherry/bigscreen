/* When a stopped mpv counts as stuck (src/ui/mpv_stop.c), driven by a
 * scripted event queue and a fake clock. */
#include "../test.h"
#include "ui/mpv_stop.h"

#include <stdint.h>

#define S 1000000000LL /* one second in ns */
#define MS 1000000LL

/* A scripted queue: each event becomes readable at its time; `flood`
 * makes an OTHER event readable at every read once the script is used up,
 * and `trickle` one every `trickle` ns (from 0). Reading takes `cost` of
 * clock time. An event's name is its item's (default: one per kind); a
 * flood's or trickle's is "log-message". An item with `log` set is a log
 * line, handed to the stop as the adapter does. */
typedef struct script {
    int64_t now;
    struct {
        int64_t at;
        bs_mpv_stop_event ev;
        const char *name;
        const char *log;
        uint64_t load; /* an END_FILE's load; 0 = load 1 */
    } items[24];
    int count, next;
    bool flood;
    int64_t trickle, trickled; /* trickled: the last trickle event's time */
    int64_t cost;
    int reads;
    bs_mpv_stop *stop; /* for log lines */
} script;

static const char *const kind_names[] = {"none", "end-file", "get-property-reply(path)", "log-message"};

static bs_mpv_stop_event script_item(script *q, const char **name, uint64_t *load_id)
{
    int i = q->next++;
    *load_id = q->items[i].load ? q->items[i].load : 1;
    *name = q->items[i].name ? q->items[i].name : kind_names[q->items[i].ev];
    if (q->items[i].log && q->stop)
        bs_mpv_stop_quit_log(q->stop, "cplayer", q->items[i].log);
    return q->items[i].ev;
}

static bs_mpv_stop_event script_next(void *self, double timeout_s, const char **name, uint64_t *load_id)
{
    *load_id = 1;
    script *q = self;
    q->reads++;
    q->now += q->cost;
    if (q->next < q->count) {
        int64_t at = q->items[q->next].at;
        if (at <= q->now)
            return script_item(q, name, load_id);
        int64_t wait = (int64_t)(timeout_s * 1e9);
        if (at <= q->now + wait) {
            q->now = at;
            return script_item(q, name, load_id);
        }
        q->now += wait;
        return BS_MPV_STOP_EV_NONE;
    }
    *name = "log-message";
    if (q->flood)
        return BS_MPV_STOP_EV_OTHER;
    if (q->trickle) {
        int64_t at = q->trickled + q->trickle;
        if (at <= q->now + (int64_t)(timeout_s * 1e9)) {
            if (at > q->now)
                q->now = at;
            q->trickled = at;
            return BS_MPV_STOP_EV_OTHER;
        }
    }
    q->now += (int64_t)(timeout_s * 1e9);
    return BS_MPV_STOP_EV_NONE;
}

static int64_t script_now(void *self) { return ((script *)self)->now; }

static bs_mpv_stop_wait_result wait_on(bs_mpv_stop *s, script *q)
{
    q->stop = s;
    bs_mpv_stop_queue queue = {.self = q, .next = script_next, .now_ns = script_now};
    return bs_mpv_stop_wait(s, &queue);
}

static void add(script *q, int64_t at, bs_mpv_stop_event ev)
{
    q->items[q->count].at = at;
    q->items[q->count].ev = ev;
    q->count++;
}

static void add_named(script *q, int64_t at, const char *name, const char *log)
{
    add(q, at, BS_MPV_STOP_EV_OTHER);
    q->items[q->count - 1].name = name;
    q->items[q->count - 1].log = log;
}

static void test_end_file_queued_past_the_limit_is_not_stuck(void)
{
    /* The loop looked at the queue for 3 s after the stop; END_FILE came
     * just after its last look, and detach starts past the limit. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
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
    bs_mpv_stop_sent(&s, 1, 0);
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
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, 1 * S);
    /* A live core flooding the queue: read up to 2 s observed (1 s more),
     * then at most BS_MPV_STOP_LATE_EVENTS more. */
    script q = {.now = 1 * S, .flood = true, .cost = MS};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(r.answering);
    CHECK_INT(r.events, 1000 + BS_MPV_STOP_LATE_EVENTS + 1); /* 1 ms reads up to 2 s observed, then the cap */
}

static void test_end_file_within_the_limit_ends_the_wait(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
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
    bs_mpv_stop_sent(&s, 1, 0);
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
    bs_mpv_stop_sent(&s, 1, 0);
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
    bs_mpv_stop_sent(&s, 1, 0);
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
    uint64_t probe = bs_mpv_stop_sent(&s, 1, 0);
    CHECK(probe != 0);
    CHECK(!bs_mpv_stop_probe_answer(&s, probe, false, 5 * MS)); /* a path: a file is ending */
    CHECK(s.stopping);
    CHECK(s.answering); /* and the core answered */
    CHECK_INT(s.life_ns, 5 * MS);
    CHECK(bs_mpv_stop_probe_answer(&s, probe, true, 6 * MS));
    CHECK(!s.stopping);
    CHECK(!bs_mpv_stop_stuck(&s, 10 * S)); /* the next load keeps this mpv */
}

static void test_a_stale_probe_answer_changes_nothing(void)
{
    /* stop (mpv had no file), load, stop again before the first answer is
     * read: the first answer predates the load. */
    bs_mpv_stop s = {0};
    uint64_t first = bs_mpv_stop_sent(&s, 1, 0);
    uint64_t second = bs_mpv_stop_sent(&s, 1, 100 * MS);
    CHECK(second != first);
    CHECK_INT(s.stop_ns, 0); /* the limit counts from the first unanswered stop */
    CHECK(!bs_mpv_stop_probe_answer(&s, first, true, 150 * MS));
    CHECK(!bs_mpv_stop_probe_answer(&s, first, false, 150 * MS));
    CHECK(!s.answering); /* a stale answer isn't news from this stop */
    CHECK(s.stopping);
    CHECK(bs_mpv_stop_stuck(&s, 2100 * MS));
}

static void test_the_probe_ends_the_wait(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    script q = {.now = 0};
    add(&q, 5 * MS, BS_MPV_STOP_EV_NO_FILE);
    CHECK(!wait_on(&s, &q).stuck);
}

static void test_stuck_at_a_new_load(void)
{
    bs_mpv_stop s = {0};
    CHECK(!bs_mpv_stop_stuck(&s, 100 * S));
    bs_mpv_stop_sent(&s, 1, S);
    CHECK(!bs_mpv_stop_stuck(&s, 3 * S));
    CHECK(bs_mpv_stop_stuck(&s, 3 * S + 1));
    bs_mpv_stop_end_file(&s, 1);
    CHECK(!bs_mpv_stop_stuck(&s, 10 * S));
}

static void test_a_second_detach_is_a_no_op_and_the_summary_comes_once(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_attach(&s);
    bs_mpv_stop_sent(&s, 1, 0);
    script q = {.now = 0};
    CHECK(bs_mpv_stop_detach(&s));
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    bs_mpv_stop_abandoned(&s, q.now, "at quit", &r);
    CHECK(!s.stopping);
    char line[512];
    CHECK(bs_mpv_stop_summary(&s, q.now, line, sizeof line));
    CHECK_STR(line, "1 mpv instance(s) that didn't finish stopping are left to the process exit: #1 left at quit, "
                    "2.0 s after its stop, 2.0 s of it read at quit (0 events, no end of file), its core stopped "
                    "answering (a read blocked on the Media Share?)");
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
    bs_mpv_stop_sent(&s, 1, 10 * S);
    bs_mpv_stop_abandoned(&s, 13 * S, "at a new load", NULL);
    bs_mpv_stop_sent(&s, 1, 40 * S);
    bs_mpv_stop_looked(&s, 40 * S + 10 * MS);
    bs_mpv_stop_heard(&s, 44800 * MS); /* a log line from the teardown */
    bs_mpv_stop_abandoned(&s, 45 * S, "at quit",
                          &(bs_mpv_stop_wait_result){.stuck = true, .answering = true, .listened_ns = 5 * S,
                                                     .events = 7});
    char line[512];
    CHECK(bs_mpv_stop_summary(&s, 45 * S, line, sizeof line));
    CHECK_STR(line, "2 mpv instance(s) that didn't finish stopping are left to the process exit: #1 left at a new "
                    "load 32.0 s ago, 3.0 s after its stop, its core stopped answering (a read blocked on the Media "
                    "Share?); #2 left at quit, 5.0 s after its stop, 5.0 s of it read at quit (7 events, no end of "
                    "file), its core still answering 4.8 s after the stop (a slow teardown?)");
}

static void test_a_slow_teardown_that_answers_is_left_at_2_s(void)
{
    /* mpv's teardown logs as it goes and the file would end 3.5 s after
     * the stop: past the 2 s limit, which holds whatever the core does. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, -5 * MS);
    script q = {.now = 10 * MS};
    for (int i = 1; i <= 6; i++)
        add(&q, i * 500 * MS, BS_MPV_STOP_EV_OTHER);
    add(&q, 3500 * MS, BS_MPV_STOP_EV_END_FILE);
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(r.answering);
    CHECK_INT(r.events, 4); /* 0.5 s to 2.0 s */
    CHECK_INT(r.listened_ns, BS_MPV_STOP_STUCK_NS);
}

static void test_an_answering_stop_that_never_ends_is_left_at_2_s(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, -5 * MS);
    script q = {.now = 10 * MS, .trickle = 300 * MS};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(r.answering);
    CHECK_INT(r.listened_ns, BS_MPV_STOP_STUCK_NS);
    CHECK_INT(r.events, 6); /* 0.3 s to 1.8 s */
    char line[384];
    bs_mpv_stop_abandon_line(&s, q.now, "at quit", &r, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 2.0 s; 2.0 s of that read at quit, 6 events, none the end "
                    "of file: log-message x6, the last 1.8 s after the stop (its core was still answering 1.8 s "
                    "after the stop: a slow teardown, e.g. software 4K decode): leaving that mpv behind at quit");
    bs_mpv_stop_abandoned(&s, q.now, "at quit", &r);
    CHECK(s.records[0].answering);
    CHECK(!s.records[0].silent);
    CHECK_INT(s.records[0].life_age_ns, 1800 * MS);
}

static void test_a_core_that_went_silent_is_told_from_one_still_answering(void)
{
    /* The render API deadlock (player_mpv.c's start_mpv): the teardown
     * starts, says a little, then blocks for good. Its last sign of life is
     * 1.6 s old at the abandon: it went silent, it isn't still answering. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, -5 * MS);
    script q = {.now = 10 * MS};
    add_named(&q, 200 * MS, "audio-reconfig", NULL);
    add_named(&q, 400 * MS, "log-message", "[vo/libmpv] mpv_render_context_render() not being called or stuck.");
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(r.answering);
    CHECK_INT(r.listened_ns, BS_MPV_STOP_STUCK_NS);
    char line[512];
    bs_mpv_stop_abandon_line(&s, q.now, "at quit", &r, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 2.0 s; 2.0 s of that read at quit, 2 events, none the end "
                    "of file: audio-reconfig x1, log-message x1, the last 0.4 s after the stop, the last log line "
                    "\"[cplayer] [vo/libmpv] mpv_render_context_render() not being called or stuck.\" (its core "
                    "went silent 0.4 s after the stop): leaving that mpv behind at quit");
    bs_mpv_stop_abandoned(&s, q.now, "at quit", &r);
    CHECK(s.records[0].silent);
    CHECK(bs_mpv_stop_summary(&s, q.now, line, sizeof line));
    CHECK_STR(line, "1 mpv instance(s) that didn't finish stopping are left to the process exit: #1 left at quit, "
                    "2.0 s after its stop, 2.0 s of it read at quit (2 events: audio-reconfig x1, log-message x1, "
                    "the last 0.4 s after the stop, the last log line \"[cplayer] [vo/libmpv] "
                    "mpv_render_context_render() not being called or stuck.\", no end of file), its core went "
                    "silent 0.4 s after the stop");
}

static void test_silent_is_more_than_a_second_without_life(void)
{
    /* The line is drawn at BS_MPV_STOP_SILENT_NS since the last sign of
     * life, at the abandon. */
    char line[384];
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, 1 * MS);
    bs_mpv_stop_heard(&s, 500 * MS);
    bs_mpv_stop_abandon_line(&s, 1500 * MS, "at a new load", NULL, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 1.5 s (its core was still answering 0.5 s after the stop: a "
                    "slow teardown, e.g. software 4K decode): leaving that mpv behind at a new load");
    bs_mpv_stop_abandon_line(&s, 1501 * MS, "at a new load", NULL, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 1.5 s (its core went silent 0.5 s after the stop): leaving "
                    "that mpv behind at a new load");
}

static void test_a_silent_stop_is_left_at_2_s_as_unresponsive(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, -5 * MS);
    script q = {.now = 10 * MS};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(!r.answering);
    CHECK_INT(r.listened_ns, BS_MPV_STOP_STUCK_NS);
    char line[384];
    bs_mpv_stop_abandon_line(&s, q.now, "at quit", &r, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 2.0 s; 2.0 s of that read at quit, 0 events, none the end "
                    "of file (its core stopped answering: a read blocked on the Media Share?): leaving that mpv "
                    "behind at quit");
    bs_mpv_stop_abandoned(&s, q.now, "at quit", &r);
    CHECK(!s.records[0].answering);
}

static void test_events_left_from_before_the_stop_are_not_life(void)
{
    /* Nobody read the queue since before the stop: what is queued may be
     * from playback. Only events after an empty read count. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, -5 * MS);
    bs_mpv_stop_heard(&s, 1 * MS); /* the drain, before the queue was empty */
    CHECK(!s.answering);
    script q = {.now = 2500 * MS};
    add(&q, -2 * MS, BS_MPV_STOP_EV_OTHER);
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(!r.answering);
    CHECK_INT(r.events, 1);
    CHECK_INT(r.listened_ns, BS_MPV_STOP_STUCK_NS);
}

static void test_the_probes_a_file_counts_as_life(void)
{
    /* The probe's answer is a reply to the stop's own request: life even
     * before the queue was found empty. Nothing else comes: left at 2 s,
     * and by then the core has gone silent. */
    bs_mpv_stop s = {0};
    uint64_t probe = bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, -5 * MS);
    CHECK(!bs_mpv_stop_probe_answer(&s, probe, false, 3 * MS));
    script q = {.now = 10 * MS};
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(r.answering);
    CHECK_INT(r.listened_ns, BS_MPV_STOP_STUCK_NS);
    char line[384];
    bs_mpv_stop_abandon_line(&s, q.now, "at quit", &r, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 2.0 s; 2.0 s of that read at quit, 0 events, none the end "
                    "of file (its core went silent 0.0 s after the stop): leaving that mpv behind at quit");
}

static void test_a_new_load_gives_an_answering_stop_2_s(void)
{
    bs_mpv_stop s = {0};
    uint64_t probe = bs_mpv_stop_sent(&s, 1, 0);
    CHECK(!bs_mpv_stop_probe_answer(&s, probe, false, 3 * MS));
    CHECK(bs_mpv_stop_stuck(&s, 2001 * MS));
    char line[384];
    bs_mpv_stop_abandon_line(&s, 2500 * MS, "at a new load", NULL, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 2.5 s (its core went silent 0.0 s after the stop): leaving "
                    "that mpv behind at a new load");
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
        bs_mpv_stop_sent(&s, 1, i * 10 * S);
        bs_mpv_stop_abandoned(&s, i * 10 * S + 3 * S, "at a new load", NULL);
    }
    char line[1024];
    CHECK(bs_mpv_stop_summary(&s, 100 * S, line, sizeof line));
    CHECK_CONTAINS(line, "6 mpv instance(s)");
    CHECK_CONTAINS(line, "#4 left");
    CHECK_CONTAINS(line, " and 2 more");
    char tiny[16];
    bs_mpv_stop_sent(&s, 1, 200 * S);
    bs_mpv_stop_abandoned(&s, 203 * S, "at quit", NULL);
    CHECK(bs_mpv_stop_summary(&s, 203 * S, tiny, sizeof tiny)); /* cut short, never overrun */
    CHECK_INT(strlen(tiny), sizeof tiny - 1);
}

static void test_the_abandon_line_says_what_was_read(void)
{
    /* winbox: the stop at 0, detach 0.9 s later (the mode change);
     * five events queued meanwhile, then nothing: left at 2.9 s. */
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, -5 * MS);
    script q = {.now = 900 * MS};
    add_named(&q, 100 * MS, "log-message", "short line\n");
    add_named(&q, 200 * MS, "property-change(core-idle)", NULL);
    add_named(&q, 300 * MS, "log-message", "another\n");
    add_named(&q, 400 * MS, "property-change(core-idle)", NULL);
    add_named(&q, 500 * MS, "log-message",
              "a very long line from the teardown of the video decoder threads that goes on past eighty characters\n");
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(!r.answering);
    CHECK_INT(r.events, 5);
    CHECK_INT(s.quit.used, 2);
    CHECK_INT(s.quit.kinds[0].count, 3);
    CHECK_INT(s.quit.kinds[1].count, 2);
    CHECK_INT(s.quit.last_ns, 900 * MS);
    CHECK_INT(strlen(s.quit.last_log), BS_MPV_STOP_LOG_TEXT - 1);
    char line[1024];
    bs_mpv_stop_abandon_line(&s, q.now, "at quit", &r, line, sizeof line);
    CHECK_STR(line, "mpv didn't finish stopping within 2.9 s; 2.0 s of that read at quit, 5 events, none the end "
                    "of file: log-message x3, property-change(core-idle) x2, the last 0.9 s after the stop, the "
                    "last log line \"[cplayer] a very long line from the teardown of the video decoder threads "
                    "that g\" (its core stopped answering: a read blocked on the Media Share?): leaving that "
                    "mpv behind at quit");
    bs_mpv_stop_abandoned(&s, q.now, "at quit", &r);
    char summary[1024];
    CHECK(bs_mpv_stop_summary(&s, q.now, summary, sizeof summary));
    CHECK_STR(summary, "1 mpv instance(s) that didn't finish stopping are left to the process exit: #1 left at quit, "
                       "2.9 s after its stop, 2.0 s of it read at quit (5 events: log-message x3, "
                       "property-change(core-idle) x2, the last 0.9 s after the stop, the last log line \"[cplayer] a "
                       "very long line from the teardown of the video decoder threads that g\", no end of "
                       "file), its core stopped answering (a read blocked on the Media Share?)");
}

static void test_the_tally_is_bounded(void)
{
    /* More names than kinds: the rest counted as "more". A slow teardown
     * that answers; the last event 1.8 s after the stop. */
    static const char *const names[] = {"a", "b", "c", "d", "e", "f", "g", "h"};
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_looked(&s, 50 * MS);
    script q = {.now = 100 * MS};
    for (int i = 0; i < 8; i++)
        add_named(&q, (i + 1) * 200 * MS, names[i], NULL);
    add_named(&q, 1800 * MS, "a", NULL);
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck);
    CHECK(r.answering);
    CHECK_INT(r.events, 9);
    CHECK_INT(s.quit.used, BS_MPV_STOP_KINDS);
    CHECK_INT(s.quit.more, 2);
    char text[512];
    bs_mpv_stop_tally_text(&s.quit, s.stop_ns, text, sizeof text);
    CHECK_STR(text, "a x2, b x1, c x1, d x1, e x1, f x1, +2 more, the last 1.8 s after the stop");
    char tiny[12];
    bs_mpv_stop_tally_text(&s.quit, s.stop_ns, tiny, sizeof tiny); /* cut short, never overrun */
    CHECK_INT(strlen(tiny), sizeof tiny - 1);
    /* A new wait starts a new tally; nothing read: no text. */
    bs_mpv_stop_abandoned(&s, q.now, "at quit", &r);
    bs_mpv_stop_sent(&s, 1, 10 * S);
    script q2 = {.now = 10 * S};
    add(&q2, 10 * S + 10 * MS, BS_MPV_STOP_EV_END_FILE);
    r = wait_on(&s, &q2);
    CHECK(!r.stuck);
    CHECK_INT(s.quit.events, 1);
    CHECK_STR(s.quit.kinds[0].name, "end-file");
    bs_mpv_stop_tally empty = {0};
    bs_mpv_stop_tally_text(&empty, 0, text, sizeof text);
    CHECK_STR(text, "");
}

/* ---- Stops kept per load (D-loop decision 5) ---------------------------------- */

/* UL-7 scenario 2: stop A, load B, stop B, then A's END_FILE. */
static void test_an_older_files_end_leaves_a_later_stop_out(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);        /* A */
    bs_mpv_stop_sent(&s, 2, 300 * MS); /* B */
    bs_mpv_stop_end_file(&s, 1);
    CHECK(s.stopping);
    CHECK_INT(s.stop_ns, 300 * MS); /* B's stop, counted from when it was sent */
    CHECK(!bs_mpv_stop_stuck(&s, 2 * S));
    CHECK(bs_mpv_stop_stuck(&s, 2 * S + 301 * MS)); /* a hung B is found stuck */
    bs_mpv_stop_end_file(&s, 2);
    CHECK(!s.stopping);
}

static void test_an_end_file_for_an_unknown_file_ends_nothing(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_end_file(&s, 0);
    bs_mpv_stop_end_file(&s, 9);
    CHECK(s.stopping);
    CHECK_INT(s.pending_count, 1);
}

static void test_an_older_probes_no_file_ends_the_stops_before_it(void)
{
    bs_mpv_stop s = {0};
    uint64_t p1 = bs_mpv_stop_sent(&s, 1, 0); /* A never started: no END_FILE will come */
    uint64_t p2 = bs_mpv_stop_sent(&s, 2, 100 * MS);
    CHECK(!bs_mpv_stop_probe_answer(&s, p1, true, 150 * MS)); /* B's stop is still out */
    CHECK(s.stopping);
    CHECK_INT(s.pending_count, 1);
    CHECK_INT(s.pending[0].load_id, 2);
    CHECK(!bs_mpv_stop_probe_answer(&s, p2, false, 160 * MS));
    CHECK(s.answering); /* the latest probe's "a file" */
    bs_mpv_stop_end_file(&s, 2);
    CHECK(!s.stopping);
}

static void test_the_latest_probes_no_file_ends_every_stop(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_sent(&s, 1, 0);
    uint64_t p2 = bs_mpv_stop_sent(&s, 2, 100 * MS);
    CHECK(bs_mpv_stop_probe_answer(&s, p2, true, 150 * MS));
    CHECK(!s.stopping);
    CHECK_INT(s.pending_count, 0);
}

static void test_the_same_file_stopped_twice_is_one_stop(void)
{
    bs_mpv_stop s = {0};
    uint64_t p1 = bs_mpv_stop_sent(&s, 1, 0);
    uint64_t p2 = bs_mpv_stop_sent(&s, 1, 100 * MS);
    CHECK_INT(s.pending_count, 1);
    CHECK_INT(s.stop_ns, 0);
    CHECK(!bs_mpv_stop_probe_answer(&s, p1, true, 150 * MS)); /* only its latest probe ends it */
    CHECK(s.stopping);
    CHECK(bs_mpv_stop_probe_answer(&s, p2, true, 160 * MS));
}

static void test_more_stops_than_are_kept_apart(void)
{
    bs_mpv_stop s = {0};
    for (uint64_t i = 1; i <= 20; i++)
        bs_mpv_stop_sent(&s, i, (int64_t)i * MS);
    CHECK_INT(s.pending_count, BS_MPV_STOP_PENDING);
    CHECK_INT(s.stop_ns, 1 * MS); /* the limit still counts from the first */
    CHECK_INT(s.pending[BS_MPV_STOP_PENDING - 1].load_id, 20);
}

/* Two stops out at quit; the first file's END_FILE comes, the second never. */
static void test_the_wait_at_quit_reads_past_an_older_files_end(void)
{
    bs_mpv_stop s = {0};
    bs_mpv_stop_attach(&s);
    bs_mpv_stop_sent(&s, 1, 0);
    bs_mpv_stop_sent(&s, 2, 0);
    script q = {.now = 0};
    add(&q, 100 * MS, BS_MPV_STOP_EV_END_FILE); /* load 1's */
    bs_mpv_stop_wait_result r = wait_on(&s, &q);
    CHECK(r.stuck); /* not "ended": load 2's stop is still out */
    CHECK(q.now >= BS_MPV_STOP_STUCK_NS);
    CHECK_INT(s.pending_count, 1);
    CHECK_INT(s.pending[0].load_id, 2);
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
    RUN(test_a_slow_teardown_that_answers_is_left_at_2_s);
    RUN(test_an_answering_stop_that_never_ends_is_left_at_2_s);
    RUN(test_a_core_that_went_silent_is_told_from_one_still_answering);
    RUN(test_silent_is_more_than_a_second_without_life);
    RUN(test_a_silent_stop_is_left_at_2_s_as_unresponsive);
    RUN(test_events_left_from_before_the_stop_are_not_life);
    RUN(test_the_probes_a_file_counts_as_life);
    RUN(test_a_new_load_gives_an_answering_stop_2_s);
    RUN(test_no_abandons_no_summary);
    RUN(test_many_abandons_are_counted);
    RUN(test_the_abandon_line_says_what_was_read);
    RUN(test_the_tally_is_bounded);
    RUN(test_an_older_files_end_leaves_a_later_stop_out);
    RUN(test_an_end_file_for_an_unknown_file_ends_nothing);
    RUN(test_an_older_probes_no_file_ends_the_stops_before_it);
    RUN(test_the_latest_probes_no_file_ends_every_stop);
    RUN(test_the_same_file_stopped_twice_is_one_stop);
    RUN(test_more_stops_than_are_kept_apart);
    RUN(test_the_wait_at_quit_reads_past_an_older_files_end);
    return test_report();
}
