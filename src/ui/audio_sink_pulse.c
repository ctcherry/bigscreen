/* Closing the audio device over the pulse protocol (Linux with libpulse);
 * see audio_sink.h. Everything below runs on the pa_threaded_mainloop's
 * thread, one release at a time stepping through callbacks, except
 * bs_audio_sink_release, which starts one with the mainloop's lock held.
 *
 * libpulse is opened on the first bs_audio_sink_create (dynlib.h), as
 * libmpv is: linked, it would load ~20 more libraries (libsndfile and its
 * codecs, D-Bus, systemd) at every launch, and it is only used with
 * BIGSCREEN_EXP_AUDIO_AFTER_HOLD. Only its headers are needed to build. */
#include "ui/audio_sink.h"

#include <pulse/pulseaudio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "ui/dynlib.h"

#define PULSE_LIB "libpulse.so.0"

#define PA_FUNCS(X) \
    X(pa_context_connect) X(pa_context_disconnect) X(pa_context_errno) X(pa_context_get_server_info)          \
    X(pa_context_get_sink_info_list) X(pa_context_get_state) X(pa_context_new) X(pa_context_rttime_new)       \
    X(pa_context_rttime_restart) X(pa_context_set_state_callback) X(pa_context_set_subscribe_callback)        \
    X(pa_context_subscribe) X(pa_context_suspend_sink_by_index) X(pa_context_unref) X(pa_operation_cancel)   \
    X(pa_operation_get_state) X(pa_operation_unref)                                                           \
    X(pa_rtclock_now) X(pa_strerror) X(pa_threaded_mainloop_free) X(pa_threaded_mainloop_get_api)             \
    X(pa_threaded_mainloop_lock) X(pa_threaded_mainloop_new) X(pa_threaded_mainloop_set_name)                 \
    X(pa_threaded_mainloop_start) X(pa_threaded_mainloop_stop) X(pa_threaded_mainloop_unlock)

#define FIELD(name) bs_dynlib_fn name;
static struct {
    bool tried, ok;
    PA_FUNCS(FIELD)
} L;
#undef FIELD

/* The function, typed; only called once load_pulse() succeeded. */
#define PA(name) ((__typeof__(&name))L.name)

/* Opens libpulse and finds every function, once (the loop's thread). */
static bool load_pulse(void)
{
    if (L.tried)
        return L.ok;
    L.tried = true;
    char why[256] = "";
    void *lib = bs_dynlib_open(PULSE_LIB, why, sizeof why);
    if (!lib) {
        BS_LOG_W("audio", "%s can't be loaded: %s", PULSE_LIB, why);
        return false;
    }
#define FIND(name)                                                                                          \
    if (!(L.name = bs_dynlib_sym(lib, #name))) {                                                            \
        BS_LOG_W("audio", "%s has no %s", PULSE_LIB, #name);                                                \
        return false;                                                                                       \
    }
    PA_FUNCS(FIND)
#undef FIND
    BS_LOG_D("audio", "%s loaded on first use", PULSE_LIB);
    L.ok = true;
    return true;
}

#define CONNECT_CAP_US (2000 * PA_USEC_PER_MSEC) /* the server hasn't answered: give up */
#define RUNNING_CAP_US (250 * PA_USEC_PER_MSEC)  /* a stream still draining */
#define SUSPEND_CAP_US (100 * PA_USEC_PER_MSEC)  /* the acks and SUSPENDED */
#define LIST_CAP_US (100 * PA_USEC_PER_MSEC)     /* past RUNNING_CAP_US: the last sink list */
#define MAX_SINKS 32

typedef enum { STAGE_NONE, STAGE_CONNECTING, STAGE_WAIT_IDLE, STAGE_SUSPENDING } release_stage;

typedef struct sink_entry {
    uint32_t index;
    pa_sink_state_t state;
    char name[96];
} sink_entry;

struct bs_audio_sink {
    pa_threaded_mainloop *ml;
    pa_context *ctx;
    void (*done)(void *ctx, const bs_audio_sink_result *result);
    void *done_ctx;
    int pipewire;    /* the server: 1 pipewire-pulse, -1 something else, 0 not known yet */
    char server[80]; /* its name and version, for the note */
    bool reconnect;  /* the server misbehaved (no name, no sink list): connect again at the next release */
    /* The release in flight. */
    bool busy, again;
    unsigned gen;    /* counts releases, to tell a finished one from the next */
    release_stage stage;
    pa_usec_t t0, deadline;
    pa_time_event *timer;
    /* The last sink list, and one in flight. */
    bool listing, relist;
    sink_entry sinks[MAX_SINKS];
    int sink_count;
    /* What is being suspended. */
    uint32_t targets[MAX_SINKS];
    int target_count;
    pa_operation *suspend_ops[MAX_SINKS]; /* cancelled when the release ends: a late ack mustn't count for the next */
    int suspend_op_count;
    int acks_left;
    bool ack_failed;
    char left_running[96]; /* a sink another stream kept RUNNING, for the note */
};

static void list_sinks(bs_audio_sink *s);
static void step(bs_audio_sink *s);

static double ms_since(pa_usec_t t0) { return (double)(PA(pa_rtclock_now)() - t0) / PA_USEC_PER_MSEC; }

static void stop_timer(bs_audio_sink *s)
{
    if (s->timer) {
        PA(pa_threaded_mainloop_get_api)(s->ml)->time_free(s->timer);
        s->timer = NULL;
    }
}

/* Cancels the suspends still unanswered (a release past its cap). */
static void drop_suspends(bs_audio_sink *s)
{
    for (int i = 0; i < s->suspend_op_count; i++) {
        if (PA(pa_operation_get_state)(s->suspend_ops[i]) == PA_OPERATION_RUNNING)
            PA(pa_operation_cancel)(s->suspend_ops[i]);
        PA(pa_operation_unref)(s->suspend_ops[i]);
    }
    s->suspend_op_count = 0;
}

static void begin(bs_audio_sink *s)
{
    s->busy = true;
    s->gen++;
    s->stage = STAGE_CONNECTING;
    s->t0 = PA(pa_rtclock_now)();
    step(s);
}

static void finish(bs_audio_sink *s, bool closed, const char *fmt, ...)
{
    stop_timer(s);
    drop_suspends(s);
    bs_audio_sink_result r = {.closed = closed, .ms = ms_since(s->t0)};
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r.note, sizeof r.note, fmt, ap);
    va_end(ap);
    s->busy = false;
    s->stage = STAGE_NONE;
    s->done(s->done_ctx, &r);
    if (s->again) {
        s->again = false;
        begin(s);
    }
}

static void on_timer(pa_mainloop_api *api, pa_time_event *e, const struct timeval *tv, void *userdata);

static void arm_timer(bs_audio_sink *s, pa_usec_t at)
{
    if (s->timer)
        PA(pa_context_rttime_restart)(s->ctx, s->timer, at);
    else
        s->timer = PA(pa_context_rttime_new)(s->ctx, at, on_timer, s);
}

static const sink_entry *find_sink(const bs_audio_sink *s, uint32_t index)
{
    for (int i = 0; i < s->sink_count; i++)
        if (s->sinks[i].index == index)
            return &s->sinks[i];
    return NULL;
}

static void on_suspended(pa_context *c, int success, void *userdata)
{
    (void)c;
    bs_audio_sink *s = userdata;
    if (s->stage != STAGE_SUSPENDING)
        return; /* answered after the cap */
    if (!success)
        s->ack_failed = true;
    if (--s->acks_left == 0)
        list_sinks(s); /* SUSPENDED yet? */
}

/* Every IDLE sink is suspended; a RUNNING one (another application's
 * stream, past the cap) is left alone. */
static void suspend_idle(bs_audio_sink *s)
{
    s->target_count = 0;
    s->left_running[0] = '\0';
    for (int i = 0; i < s->sink_count; i++) {
        if (s->sinks[i].state == PA_SINK_IDLE)
            s->targets[s->target_count++] = s->sinks[i].index;
        else if (s->sinks[i].state == PA_SINK_RUNNING)
            snprintf(s->left_running, sizeof s->left_running, "%s", s->sinks[i].name);
    }
    if (!s->target_count) {
        if (s->left_running[0])
            finish(s, true, "nothing idle to suspend; %s is kept running by another stream", s->left_running);
        else
            finish(s, true, "every sink was suspended already");
        return;
    }
    s->stage = STAGE_SUSPENDING;
    s->deadline = PA(pa_rtclock_now)() + SUSPEND_CAP_US;
    s->acks_left = s->target_count;
    s->ack_failed = false;
    arm_timer(s, s->deadline);
    unsigned gen = s->gen;
    for (int i = 0; i < s->target_count && s->gen == gen && s->busy; i++) {
        pa_operation *op = PA(pa_context_suspend_sink_by_index)(s->ctx, s->targets[i], 1, on_suspended, s);
        if (op)
            s->suspend_ops[s->suspend_op_count++] = op;
        else
            on_suspended(s->ctx, 0, s); /* may finish this release */
    }
}

/* The suspended sinks, for the note: "alsa_output.x (+1 more)". */
static void describe_targets(const bs_audio_sink *s, char *out, size_t size)
{
    const sink_entry *first = find_sink(s, s->targets[0]);
    if (s->target_count > 1)
        snprintf(out, size, "%s (+%d more)", first ? first->name : "?", s->target_count - 1);
    else
        snprintf(out, size, "%s", first ? first->name : "?");
}

/* Whether every target reads SUSPENDED in the last list. */
static bool all_suspended(const bs_audio_sink *s)
{
    for (int i = 0; i < s->target_count; i++) {
        const sink_entry *e = find_sink(s, s->targets[i]);
        if (e && e->state != PA_SINK_SUSPENDED)
            return false; /* a sink that went away counts as closed */
    }
    return true;
}

static void finish_suspended(bs_audio_sink *s, bool seen)
{
    char names[128];
    describe_targets(s, names, sizeof names);
    const char *running = s->left_running[0] ? "; left running by another stream: " : "";
    if (s->ack_failed)
        finish(s, false, "suspending %s was refused: %s", names, PA(pa_strerror)(PA(pa_context_errno)(s->ctx)));
    else if (s->acks_left > 0)
        finish(s, false, "suspending %s wasn't answered in %d ms", names, (int)(SUSPEND_CAP_US / PA_USEC_PER_MSEC));
    else if (seen)
        finish(s, true, "suspended %s%s%s", names, running, s->left_running);
    else
        finish(s, true, "suspended %s (acknowledged, not seen SUSPENDED in %d ms)%s%s", names,
               (int)(SUSPEND_CAP_US / PA_USEC_PER_MSEC), running, s->left_running);
}

/* A fresh sink list is in. */
static void on_list(bs_audio_sink *s)
{
    if (s->stage == STAGE_WAIT_IDLE) {
        bool running = false;
        for (int i = 0; i < s->sink_count; i++)
            running |= s->sinks[i].state == PA_SINK_RUNNING;
        if (running && PA(pa_rtclock_now)() < s->deadline)
            return; /* a sink event (or the cap's timer) lists again */
        suspend_idle(s);
    } else if (s->stage == STAGE_SUSPENDING) {
        if (s->acks_left == 0 && all_suspended(s))
            finish_suspended(s, true);
    }
}

static void on_sink(pa_context *c, const pa_sink_info *info, int eol, void *userdata)
{
    (void)c;
    bs_audio_sink *s = userdata;
    if (eol < 0) {
        s->listing = s->relist = false;
        if (s->busy)
            finish(s, false, "couldn't list the sinks: %s", PA(pa_strerror)(PA(pa_context_errno)(s->ctx)));
        return;
    }
    if (!eol) {
        if (s->sink_count < MAX_SINKS) {
            sink_entry *e = &s->sinks[s->sink_count++];
            e->index = info->index;
            e->state = info->state;
            snprintf(e->name, sizeof e->name, "%s", info->name ? info->name : "?");
        }
        return;
    }
    s->listing = false;
    if (s->relist) {
        list_sinks(s); /* a sink changed while this list was made */
        return;
    }
    if (s->busy)
        on_list(s);
}

static void list_sinks(bs_audio_sink *s)
{
    if (s->listing) {
        s->relist = true;
        return;
    }
    s->listing = true;
    s->relist = false;
    s->sink_count = 0;
    pa_operation *op = PA(pa_context_get_sink_info_list)(s->ctx, on_sink, s);
    if (op) {
        PA(pa_operation_unref)(op);
        return;
    }
    s->listing = false;
    finish(s, false, "couldn't list the sinks: %s", PA(pa_strerror)(PA(pa_context_errno)(s->ctx)));
}

/* Where a release goes next, from the connection's state. */
static void step(bs_audio_sink *s)
{
    if (!s->busy || s->stage != STAGE_CONNECTING)
        return;
    pa_context_state_t st = PA(pa_context_get_state)(s->ctx);
    if (!PA_CONTEXT_IS_GOOD(st)) {
        finish(s, false, "no connection to the pulse server: %s", PA(pa_strerror)(PA(pa_context_errno)(s->ctx)));
        return;
    }
    if (st != PA_CONTEXT_READY || !s->pipewire) {
        arm_timer(s, s->t0 + CONNECT_CAP_US); /* the state or server callback steps again */
        return;
    }
    if (s->pipewire < 0) {
        finish(s, false, "the sound server is %s, not pipewire-pulse", s->server);
        return;
    }
    s->stage = STAGE_WAIT_IDLE;
    s->deadline = PA(pa_rtclock_now)() + RUNNING_CAP_US;
    arm_timer(s, s->deadline);
    list_sinks(s);
}

static void on_timer(pa_mainloop_api *api, pa_time_event *e, const struct timeval *tv, void *userdata)
{
    (void)api, (void)e, (void)tv;
    bs_audio_sink *s = userdata;
    switch (s->stage) {
    case STAGE_CONNECTING:
        finish(s, false, "the pulse server didn't answer in %d ms", (int)(CONNECT_CAP_US / PA_USEC_PER_MSEC));
        break;
    case STAGE_WAIT_IDLE: {
        if (PA(pa_rtclock_now)() >= s->deadline + LIST_CAP_US) {
            /* The server took the requests but answers none of them:
             * a fresh connection for the next release. */
            s->reconnect = true;
            finish(s, false, "the sinks weren't listed in %d ms",
                   (int)((RUNNING_CAP_US + LIST_CAP_US) / PA_USEC_PER_MSEC));
            break;
        }
        unsigned gen = s->gen;
        list_sinks(s); /* past the cap: whatever is IDLE now */
        if (s->gen == gen && s->busy && s->stage == STAGE_WAIT_IDLE)
            arm_timer(s, s->deadline + LIST_CAP_US); /* and at most this long for that list */
        break;
    }
    case STAGE_SUSPENDING:
        finish_suspended(s, false);
        break;
    default:
        break;
    }
}

static void on_server(pa_context *c, const pa_server_info *info, void *userdata)
{
    bs_audio_sink *s = userdata;
    if (!info) {
        /* Not "not PipeWire" for good: connect again at the next release. */
        s->reconnect = true;
        if (s->busy)
            finish(s, false, "couldn't read the sound server's name: %s", PA(pa_strerror)(PA(pa_context_errno)(c)));
        return;
    }
    const char *name = info->server_name ? info->server_name : "?";
    snprintf(s->server, sizeof s->server, "%s %s", name, info->server_version ? info->server_version : "");
    s->pipewire = strstr(name, "PipeWire") ? 1 : -1;
    step(s);
}

static void on_event(pa_context *c, pa_subscription_event_type_t t, uint32_t index, void *userdata)
{
    (void)c, (void)t, (void)index;
    bs_audio_sink *s = userdata;
    /* A sink changed state, or a stream came or went: look again. */
    if (s->busy && (s->stage == STAGE_WAIT_IDLE || s->stage == STAGE_SUSPENDING))
        list_sinks(s);
}

static void on_state(pa_context *c, void *userdata)
{
    bs_audio_sink *s = userdata;
    pa_context_state_t st = PA(pa_context_get_state)(c);
    if (st == PA_CONTEXT_READY) {
        pa_operation *op = PA(pa_context_subscribe)(c, PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SINK_INPUT, NULL, NULL);
        if (op)
            PA(pa_operation_unref)(op);
        op = PA(pa_context_get_server_info)(c, on_server, s);
        if (op)
            PA(pa_operation_unref)(op);
        else
            on_server(c, NULL, s);
        return;
    }
    if (!PA_CONTEXT_IS_GOOD(st) && s->busy)
        finish(s, false, "lost the pulse server: %s", PA(pa_strerror)(PA(pa_context_errno)(c)));
}

bool bs_audio_sink_available(void) { return true; }

/* A new context, connecting (mainloop locked, or not yet running). */
static bool connect_context(bs_audio_sink *s)
{
    s->ctx = PA(pa_context_new)(PA(pa_threaded_mainloop_get_api)(s->ml), "bigscreen");
    if (!s->ctx)
        return false;
    s->pipewire = 0;
    s->reconnect = false;
    PA(pa_context_set_state_callback)(s->ctx, on_state, s);
    PA(pa_context_set_subscribe_callback)(s->ctx, on_event, s);
    /* No autospawn: a session without a sound server answers "couldn't". */
    PA(pa_context_connect)(s->ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL);
    return true;
}

static void drop_context(bs_audio_sink *s)
{
    stop_timer(s);
    drop_suspends(s);
    if (!s->ctx)
        return;
    PA(pa_context_set_state_callback)(s->ctx, NULL, NULL);
    PA(pa_context_set_subscribe_callback)(s->ctx, NULL, NULL);
    PA(pa_context_disconnect)(s->ctx);
    PA(pa_context_unref)(s->ctx);
    s->ctx = NULL;
    s->listing = s->relist = false;
}

bs_audio_sink *bs_audio_sink_create(void (*done)(void *ctx, const bs_audio_sink_result *result), void *ctx)
{
    if (!load_pulse())
        return NULL;
    bs_audio_sink *s = calloc(1, sizeof *s);
    if (!s)
        return NULL;
    s->done = done;
    s->done_ctx = ctx;
    s->ml = PA(pa_threaded_mainloop_new)();
    if (!s->ml) {
        free(s);
        return NULL;
    }
    PA(pa_threaded_mainloop_set_name)(s->ml, "bs-audio-sink");
    if (!connect_context(s)) {
        PA(pa_threaded_mainloop_free)(s->ml);
        free(s);
        return NULL;
    }
    if (PA(pa_threaded_mainloop_start)(s->ml) < 0) {
        PA(pa_context_unref)(s->ctx);
        PA(pa_threaded_mainloop_free)(s->ml);
        free(s);
        return NULL;
    }
    return s;
}

void bs_audio_sink_destroy(bs_audio_sink *s)
{
    if (!s)
        return;
    PA(pa_threaded_mainloop_lock)(s->ml);
    s->busy = false;
    drop_context(s);
    PA(pa_threaded_mainloop_unlock)(s->ml);
    PA(pa_threaded_mainloop_stop)(s->ml);
    PA(pa_threaded_mainloop_free)(s->ml);
    free(s);
}

void bs_audio_sink_release(bs_audio_sink *s)
{
    PA(pa_threaded_mainloop_lock)(s->ml);
    if (s->busy) {
        s->again = true;
    } else {
        /* The server went away (a PipeWire restart) or never answered:
         * connect again. Only here, outside the context's callbacks. */
        if (!s->ctx || s->reconnect || !PA_CONTEXT_IS_GOOD(PA(pa_context_get_state)(s->ctx))) {
            drop_context(s);
            if (!connect_context(s)) {
                PA(pa_threaded_mainloop_unlock)(s->ml);
                bs_audio_sink_result r = {.closed = false};
                snprintf(r.note, sizeof r.note, "couldn't make a pulse context");
                s->done(s->done_ctx, &r);
                return;
            }
        }
        begin(s);
    }
    PA(pa_threaded_mainloop_unlock)(s->ml);
}
