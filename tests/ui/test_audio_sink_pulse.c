/* The pulse sink's state machine (src/ui/audio_sink_pulse.c, ticket 52c)
 * against a fake libpulse: the module is compiled in here, and its table
 * of libpulse functions (filled by dlopen in the app) is pointed at the
 * fakes below. No sound server, no thread: the test plays the mainloop's
 * thread, answering each request and firing the timers itself, so every
 * failure path (a server that stops answering, a lost connection, a late
 * ack, a failed server-info query) runs the same way each time. */
#include "../test.h"

#include "ui/audio_sink_pulse.c"

/* ---- The fake libpulse ------------------------------------------------------ */

struct pa_threaded_mainloop {
    int locked;
};

struct pa_time_event {
    bool alive, armed;
    pa_usec_t at;
    pa_time_event_cb_t cb;
    void *userdata;
};

typedef enum { OP_SUBSCRIBE, OP_SERVER, OP_LIST, OP_SUSPEND } op_kind;

struct pa_operation {
    op_kind kind;
    pa_operation_state_t state;
    void *cb, *userdata;
    uint32_t index; /* OP_SUSPEND: the sink */
};

struct pa_context {
    pa_context_state_t state;
    pa_context_notify_cb_t state_cb;
    void *state_ud;
    pa_context_subscribe_cb_t sub_cb;
    void *sub_ud;
};

static struct {
    pa_threaded_mainloop ml;
    pa_mainloop_api api;
    pa_usec_t now;
    pa_time_event timers[16];
    int timer_count;
    pa_operation ops[256];
    int op_count;
    pa_context ctxs[16];
    int ctx_count;
    bool connect_fails;  /* pa_context_connect fails at once */
    bool server_op_fails; /* pa_context_get_server_info returns NULL */
} F;

static pa_threaded_mainloop *f_ml_new(void) { return &F.ml; }
static void f_ml_free(pa_threaded_mainloop *m) { (void)m; }
static int f_ml_start(pa_threaded_mainloop *m) { (void)m; return 0; }
static void f_ml_stop(pa_threaded_mainloop *m) { (void)m; }
static void f_ml_lock(pa_threaded_mainloop *m) { m->locked++; }
static void f_ml_unlock(pa_threaded_mainloop *m) { m->locked--; }
static void f_ml_set_name(pa_threaded_mainloop *m, const char *name) { (void)m, (void)name; }
static pa_mainloop_api *f_ml_get_api(pa_threaded_mainloop *m) { (void)m; return &F.api; }
static void f_time_free(pa_time_event *e) { e->alive = e->armed = false; }

static pa_usec_t f_now(void) { return F.now; }

static pa_time_event *f_rttime_new(const pa_context *c, pa_usec_t at, pa_time_event_cb_t cb, void *ud)
{
    (void)c;
    pa_time_event *e = &F.timers[F.timer_count++ % 16];
    *e = (pa_time_event){.alive = true, .armed = true, .at = at, .cb = cb, .userdata = ud};
    return e;
}

static void f_rttime_restart(const pa_context *c, pa_time_event *e, pa_usec_t at)
{
    (void)c;
    e->at = at;
    e->armed = true;
}

static pa_operation *new_op(op_kind kind, void *cb, void *ud, uint32_t index)
{
    pa_operation *o = &F.ops[F.op_count++];
    *o = (pa_operation){.kind = kind, .state = PA_OPERATION_RUNNING, .cb = cb, .userdata = ud, .index = index};
    return o;
}

static void f_op_unref(pa_operation *o) { (void)o; }
static void f_op_cancel(pa_operation *o) { o->state = PA_OPERATION_CANCELLED; }
static pa_operation_state_t f_op_get_state(const pa_operation *o) { return o->state; }

static void set_state(pa_context *c, pa_context_state_t st)
{
    c->state = st;
    if (c->state_cb)
        c->state_cb(c, c->state_ud);
    if (!PA_CONTEXT_IS_GOOD(st)) /* as libpulse: the requests in flight are cancelled, unanswered */
        for (int i = 0; i < F.op_count; i++)
            if (F.ops[i].state == PA_OPERATION_RUNNING)
                F.ops[i].state = PA_OPERATION_CANCELLED;
}

static pa_context *f_ctx_new(pa_mainloop_api *api, const char *name)
{
    (void)api, (void)name;
    pa_context *c = &F.ctxs[F.ctx_count++];
    *c = (pa_context){.state = PA_CONTEXT_UNCONNECTED};
    return c;
}

static int f_connect(pa_context *c, const char *server, pa_context_flags_t flags, const pa_spawn_api *api)
{
    (void)server, (void)flags, (void)api;
    if (F.connect_fails) {
        set_state(c, PA_CONTEXT_FAILED); /* as libpulse with no socket: failed inside the call */
        return -1;
    }
    set_state(c, PA_CONTEXT_CONNECTING);
    return 0;
}

static void f_disconnect(pa_context *c) { set_state(c, PA_CONTEXT_TERMINATED); }
static void f_ctx_unref(pa_context *c) { (void)c; }
static pa_context_state_t f_get_state(const pa_context *c) { return c->state; }
static int f_errno(const pa_context *c) { (void)c; return PA_ERR_CONNECTIONREFUSED; }
static const char *f_strerror(int e) { (void)e; return "fake error"; }

static void f_set_state_cb(pa_context *c, pa_context_notify_cb_t cb, void *ud)
{
    c->state_cb = cb;
    c->state_ud = ud;
}

static void f_set_sub_cb(pa_context *c, pa_context_subscribe_cb_t cb, void *ud)
{
    c->sub_cb = cb;
    c->sub_ud = ud;
}

static pa_operation *f_subscribe(pa_context *c, pa_subscription_mask_t m, pa_context_success_cb_t cb, void *ud)
{
    (void)c, (void)m;
    return new_op(OP_SUBSCRIBE, (void *)cb, ud, 0);
}

static pa_operation *f_server_info(pa_context *c, pa_server_info_cb_t cb, void *ud)
{
    (void)c;
    return F.server_op_fails ? NULL : new_op(OP_SERVER, (void *)cb, ud, 0);
}

static pa_operation *f_sink_list(pa_context *c, pa_sink_info_cb_t cb, void *ud)
{
    (void)c;
    return new_op(OP_LIST, (void *)cb, ud, 0);
}

static pa_operation *f_suspend(pa_context *c, uint32_t idx, int suspend, pa_context_success_cb_t cb, void *ud)
{
    (void)c, (void)suspend;
    return new_op(OP_SUSPEND, (void *)cb, ud, idx);
}

static void use_fakes(void)
{
    memset(&F, 0, sizeof F);
    F.api.time_free = f_time_free;
    F.now = 1000 * PA_USEC_PER_SEC;
    L.tried = L.ok = true;
#define SET(name, fn) L.name = (bs_dynlib_fn)(fn);
    SET(pa_context_connect, f_connect) SET(pa_context_disconnect, f_disconnect) SET(pa_context_errno, f_errno)
    SET(pa_context_get_server_info, f_server_info) SET(pa_context_get_sink_info_list, f_sink_list)
    SET(pa_context_get_state, f_get_state) SET(pa_context_new, f_ctx_new) SET(pa_context_rttime_new, f_rttime_new)
    SET(pa_context_rttime_restart, f_rttime_restart) SET(pa_context_set_state_callback, f_set_state_cb)
    SET(pa_context_set_subscribe_callback, f_set_sub_cb) SET(pa_context_subscribe, f_subscribe)
    SET(pa_context_suspend_sink_by_index, f_suspend) SET(pa_context_unref, f_ctx_unref)
    SET(pa_operation_cancel, f_op_cancel) SET(pa_operation_get_state, f_op_get_state)
    SET(pa_operation_unref, f_op_unref) SET(pa_rtclock_now, f_now) SET(pa_strerror, f_strerror)
    SET(pa_threaded_mainloop_free, f_ml_free) SET(pa_threaded_mainloop_get_api, f_ml_get_api)
    SET(pa_threaded_mainloop_lock, f_ml_lock) SET(pa_threaded_mainloop_new, f_ml_new)
    SET(pa_threaded_mainloop_set_name, f_ml_set_name) SET(pa_threaded_mainloop_start, f_ml_start)
    SET(pa_threaded_mainloop_stop, f_ml_stop) SET(pa_threaded_mainloop_unlock, f_ml_unlock)
#undef SET
}

/* ---- The test's side: the server's answers ------------------------------------ */

static int answers;
static bs_audio_sink_result last;

static void done(void *ctx, const bs_audio_sink_result *r)
{
    (void)ctx;
    answers++;
    last = *r;
}

static pa_context *ctx(void) { return &F.ctxs[F.ctx_count - 1]; }

/* The oldest request of `kind` still running, or NULL. */
static pa_operation *pending(op_kind kind)
{
    for (int i = 0; i < F.op_count; i++)
        if (F.ops[i].kind == kind && F.ops[i].state == PA_OPERATION_RUNNING)
            return &F.ops[i];
    return NULL;
}

static void advance_us(pa_usec_t us)
{
    F.now += us;
    for (int i = 0; i < 16; i++) {
        pa_time_event *e = &F.timers[i];
        if (e->alive && e->armed && e->at <= F.now) {
            e->armed = false; /* one-shot until restarted, as libpulse's */
            e->cb(&F.api, e, NULL, e->userdata);
        }
    }
}

static void advance_ms(int ms) { advance_us((pa_usec_t)ms * PA_USEC_PER_MSEC); }

/* The connection is up, and the server is `name`. */
static void ready(const char *name)
{
    set_state(ctx(), PA_CONTEXT_READY);
    pa_operation *o = pending(OP_SERVER);
    CHECK(o != NULL);
    if (!o)
        return;
    o->state = PA_OPERATION_DONE;
    pa_server_info info = {.server_name = name, .server_version = "1.0"};
    ((pa_server_info_cb_t)o->cb)(ctx(), name ? &info : NULL, o->userdata);
}

typedef struct { uint32_t index; pa_sink_state_t state; const char *name; } fake_sink;

/* Answers the oldest sink list in flight. */
static bool answer_list(const fake_sink *sinks, int n)
{
    pa_operation *o = pending(OP_LIST);
    if (!o)
        return false;
    o->state = PA_OPERATION_DONE;
    for (int i = 0; i < n; i++) {
        pa_sink_info info = {.index = sinks[i].index, .state = sinks[i].state, .name = sinks[i].name};
        ((pa_sink_info_cb_t)o->cb)(ctx(), &info, 0, o->userdata);
    }
    ((pa_sink_info_cb_t)o->cb)(ctx(), NULL, 1, o->userdata);
    return true;
}

/* Acks the oldest suspend in flight; false if none (or it was cancelled). */
static bool ack(int success)
{
    pa_operation *o = pending(OP_SUSPEND);
    if (!o)
        return false;
    o->state = PA_OPERATION_DONE;
    ((pa_context_success_cb_t)o->cb)(ctx(), success, o->userdata);
    return true;
}

static const fake_sink HDMI_IDLE = {7, PA_SINK_IDLE, "alsa_output.hdmi"};
static const fake_sink HDMI_SUSPENDED = {7, PA_SINK_SUSPENDED, "alsa_output.hdmi"};
static const fake_sink HDMI_RUNNING = {7, PA_SINK_RUNNING, "alsa_output.hdmi"};

static bs_audio_sink *ready_sink(void)
{
    use_fakes();
    answers = 0;
    bs_audio_sink *s = bs_audio_sink_create(done, NULL);
    CHECK(s != NULL);
    ready("PulseAudio (on PipeWire 1.4.9)");
    return s;
}

/* ---- Tests ------------------------------------------------------------------ */

static void test_an_idle_sink_is_suspended_and_answered_closed_once(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    CHECK(ack(1));
    CHECK(answer_list(&HDMI_SUSPENDED, 1));
    CHECK_INT(answers, 1);
    CHECK(last.closed);
    CHECK(strstr(last.note, "suspended alsa_output.hdmi") != NULL);
    advance_ms(5000); /* no timer left to answer again */
    CHECK_INT(answers, 1);
    CHECK_INT(F.ml.locked, 0);
    bs_audio_sink_destroy(s);
}

static void test_real_pulseaudio_answers_could_not(void)
{
    use_fakes();
    answers = 0;
    bs_audio_sink *s = bs_audio_sink_create(done, NULL);
    ready("pulseaudio");
    bs_audio_sink_release(s);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    CHECK(pending(OP_LIST) == NULL); /* nothing suspended */
    bs_audio_sink_destroy(s);
}

static void test_a_sink_kept_running_past_the_cap_is_left_alone_and_answered_closed(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_RUNNING, 1));
    advance_ms(250);
    CHECK(answer_list(&HDMI_RUNNING, 1));
    CHECK_INT(answers, 1);
    CHECK(last.closed);
    CHECK(strstr(last.note, "kept running") != NULL);
    CHECK(pending(OP_SUSPEND) == NULL);
    bs_audio_sink_destroy(s);
}

/* A server that takes the requests but answers no sink list: before, the
 * release never answered and every later one queued behind it. */
static void test_a_sink_list_never_answered_still_answers_and_the_next_release_runs(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    advance_ms(250);
    CHECK_INT(answers, 0);
    advance_ms(100);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    /* The next release isn't stuck behind it: it connects afresh. */
    bs_audio_sink_release(s);
    CHECK_INT(F.ctx_count, 2);
    ready("PulseAudio (on PipeWire 1.4.9)");
    CHECK(answer_list(&HDMI_IDLE, 1));
    CHECK(ack(1));
    CHECK(answer_list(&HDMI_SUSPENDED, 1));
    CHECK_INT(answers, 2);
    CHECK(last.closed);
    bs_audio_sink_destroy(s);
}

static void test_an_unanswered_suspend_answers_could_not_at_100_ms(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    advance_ms(99);
    CHECK_INT(answers, 0);
    advance_ms(1);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    CHECK(strstr(last.note, "wasn't answered") != NULL);
    bs_audio_sink_destroy(s);
}

/* The first release's suspend is answered after its cap, while the second
 * waits for its own: the late ack mustn't count for the second. */
static void test_a_late_ack_does_not_count_for_the_next_release(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    pa_operation *first = pending(OP_SUSPEND);
    advance_ms(100);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    /* The late ack: libpulse only calls back a request still running. */
    if (first->state == PA_OPERATION_RUNNING) {
        first->state = PA_OPERATION_DONE;
        ((pa_context_success_cb_t)first->cb)(ctx(), 1, first->userdata);
    }
    answer_list(&HDMI_IDLE, 1); /* a list the late ack may have asked for */
    advance_ms(100); /* the second's own suspend never answered */
    CHECK_INT(answers, 2);
    CHECK(!last.closed);
    CHECK(strstr(last.note, "wasn't answered") != NULL);
    bs_audio_sink_destroy(s);
}

static void test_a_refused_suspend_answers_could_not(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    CHECK(ack(0));
    CHECK(answer_list(&HDMI_IDLE, 1));
    advance_ms(100);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    CHECK(strstr(last.note, "refused") != NULL);
    bs_audio_sink_destroy(s);
}

/* The server goes away mid-release: one answer, and the next release
 * connects again. */
static void test_losing_the_server_mid_release_answers_once_and_the_next_reconnects(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    set_state(ctx(), PA_CONTEXT_FAILED);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    advance_ms(5000);
    CHECK_INT(answers, 1);
    bs_audio_sink_release(s);
    CHECK_INT(F.ctx_count, 2);
    CHECK_INT(answers, 1);
    ready("PulseAudio (on PipeWire 1.4.9)");
    CHECK(answer_list(&HDMI_IDLE, 1));
    CHECK(ack(1));
    CHECK(answer_list(&HDMI_SUSPENDED, 1));
    CHECK_INT(answers, 2);
    CHECK(last.closed);
    bs_audio_sink_destroy(s);
}

static void test_a_server_that_never_connects_answers_at_2_s(void)
{
    use_fakes();
    answers = 0;
    bs_audio_sink *s = bs_audio_sink_create(done, NULL);
    bs_audio_sink_release(s);
    advance_ms(1999);
    CHECK_INT(answers, 0);
    advance_ms(1);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    bs_audio_sink_destroy(s);
}

static void test_a_connection_that_fails_at_once_answers_once_inside_release(void)
{
    use_fakes();
    answers = 0;
    F.connect_fails = true;
    bs_audio_sink *s = bs_audio_sink_create(done, NULL);
    CHECK(s != NULL);
    bs_audio_sink_release(s);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    CHECK_INT(F.ml.locked, 0);
    bs_audio_sink_release(s); /* tried again */
    CHECK_INT(F.ctx_count, 3);
    CHECK_INT(answers, 2);
    advance_ms(5000);
    CHECK_INT(answers, 2);
    bs_audio_sink_destroy(s);
}

/* The server's name couldn't be read: not taken as "not PipeWire" for the
 * life of the connection; the next release connects again. */
static void test_a_failed_server_query_is_retried_on_a_new_connection(void)
{
    use_fakes();
    answers = 0;
    bs_audio_sink *s = bs_audio_sink_create(done, NULL);
    bs_audio_sink_release(s);
    ready(NULL);
    CHECK_INT(answers, 1);
    CHECK(!last.closed);
    bs_audio_sink_release(s);
    CHECK_INT(F.ctx_count, 2);
    ready("PulseAudio (on PipeWire 1.4.9)");
    CHECK(answer_list(&HDMI_IDLE, 1));
    CHECK(ack(1));
    CHECK(answer_list(&HDMI_SUSPENDED, 1));
    CHECK_INT(answers, 2);
    CHECK(last.closed);
    bs_audio_sink_destroy(s);
}

static void test_a_server_query_that_cannot_be_sent_answers_at_once(void)
{
    use_fakes();
    answers = 0;
    F.server_op_fails = true;
    bs_audio_sink *s = bs_audio_sink_create(done, NULL);
    bs_audio_sink_release(s);
    set_state(ctx(), PA_CONTEXT_READY);
    CHECK_INT(answers, 1); /* not at the 2 s cap */
    CHECK(!last.closed);
    bs_audio_sink_destroy(s);
}

/* A sink event mid-wait lists again; a release asked while one runs is
 * answered after it (two answers in all). */
static void test_a_release_asked_while_one_runs_answers_twice(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    CHECK(ack(1));
    CHECK(answer_list(&HDMI_SUSPENDED, 1));
    CHECK_INT(answers, 1);
    CHECK(answer_list(&HDMI_SUSPENDED, 1)); /* the second finds it suspended */
    CHECK_INT(answers, 2);
    CHECK(last.closed);
    bs_audio_sink_destroy(s);
}

/* mpv's stream ends while the sink waits: it lists again on the event. */
static void test_a_stream_ending_mid_wait_is_seen_on_the_event(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_RUNNING, 1));
    advance_ms(20);
    ctx()->sub_cb(ctx(), PA_SUBSCRIPTION_EVENT_SINK | PA_SUBSCRIPTION_EVENT_CHANGE, 7, ctx()->sub_ud);
    CHECK(answer_list(&HDMI_IDLE, 1));
    CHECK(ack(1));
    CHECK(answer_list(&HDMI_SUSPENDED, 1));
    CHECK_INT(answers, 1);
    CHECK(last.closed);
    CHECK(strstr(last.note, "suspended alsa_output.hdmi") != NULL);
    bs_audio_sink_destroy(s);
}

/* Destroyed mid-release: no answer, no timer or request left to call back. */
static void test_destroy_mid_release_answers_nothing_later(void)
{
    bs_audio_sink *s = ready_sink();
    bs_audio_sink_release(s);
    CHECK(answer_list(&HDMI_IDLE, 1));
    bs_audio_sink_destroy(s);
    CHECK(pending(OP_SUSPEND) == NULL);
    CHECK(pending(OP_LIST) == NULL);
    for (int i = 0; i < 16; i++)
        CHECK(!F.timers[i].alive);
    CHECK_INT(answers, 0);
    CHECK_INT(F.ml.locked, 0);
}

int main(void)
{
    RUN(test_an_idle_sink_is_suspended_and_answered_closed_once);
    RUN(test_real_pulseaudio_answers_could_not);
    RUN(test_a_sink_kept_running_past_the_cap_is_left_alone_and_answered_closed);
    RUN(test_a_sink_list_never_answered_still_answers_and_the_next_release_runs);
    RUN(test_an_unanswered_suspend_answers_could_not_at_100_ms);
    RUN(test_a_late_ack_does_not_count_for_the_next_release);
    RUN(test_a_refused_suspend_answers_could_not);
    RUN(test_losing_the_server_mid_release_answers_once_and_the_next_reconnects);
    RUN(test_a_server_that_never_connects_answers_at_2_s);
    RUN(test_a_connection_that_fails_at_once_answers_once_inside_release);
    RUN(test_a_failed_server_query_is_retried_on_a_new_connection);
    RUN(test_a_server_query_that_cannot_be_sent_answers_at_once);
    RUN(test_a_release_asked_while_one_runs_answers_twice);
    RUN(test_a_stream_ending_mid_wait_is_seen_on_the_event);
    RUN(test_destroy_mid_release_answers_nothing_later);
    return test_report();
}
