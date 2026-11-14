/* Stopping the network thread with thousands of art downloads waiting
 * (findings XC-3 and PL-3, code-review ticket 04). Each cancelled download used to
 * start the next waiting one from inside its own `done`, and the network
 * thread cancelled that one inline, so its stack grew one level per
 * waiting download until it overflowed. Drives the real network thread
 * (net_curl.c), first on its own and then under the real Artwork Pipeline,
 * with downloads held open by a local socket that never answers, and
 * counts how deep the `done` callbacks nest. Then (finding PL-4) a
 * pipeline destroyed while a worker is part way into a submit, with
 * downloads in flight and more waiting, and a submit after the final
 * shutdown at exit, also from two threads at once (finding Codex R2N-2). */
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "../cli/cli_harness_os.h"
#include "core/util.h"
#include "platform/artwork.h"
#include "platform/http_curl.h"
#include "platform/net_curl.h"
#include "osfile_test_os.h"

#define WAITING 3000

/* Accepts connections (in its backlog) and never answers. */
static cli_sock listener;
static int port;

static atomic_int submits, dones, max_depth;
static _Thread_local int depth;

static void count_depth(void)
{
    depth++;
    int seen = atomic_load(&max_depth);
    while (depth > seen && !atomic_compare_exchange_weak(&max_depth, &seen, depth))
        ;
}

static void reset_counts(void)
{
    atomic_store(&submits, 0);
    atomic_store(&dones, 0);
    atomic_store(&max_depth, 0);
}

static void submit_one(bs_net_done_fn done, void *ctx)
{
    char *url = bs_xasprintf("http://127.0.0.1:%d/art", port);
    bs_http_request q = {.url = url, .timeout_ms = 60000};
    atomic_fetch_add(&submits, 1);
    bs_net_submit(&q, "image/*", done, ctx);
    free(url);
}

/* ---- The network thread alone --------------------------------------------- */

static atomic_int left;

/* As the Artwork Pipeline's on_fetched did: each answer starts one more. */
static void submit_next(void *ctx, bs_http_response *r)
{
    count_depth();
    atomic_fetch_add(&dones, 1);
    bs_http_response_clear(r);
    if (atomic_fetch_sub(&left, 1) > 0)
        submit_one(submit_next, ctx);
    depth--;
}

static void test_a_submit_from_a_cancelled_done_is_cancelled_one_level_deep(void)
{
    reset_counts();
    atomic_store(&left, WAITING);
    submit_one(submit_next, NULL);
    bs_net_shutdown();
    CHECK_INT(atomic_load(&submits), WAITING + 1);
    CHECK_INT(atomic_load(&dones), atomic_load(&submits)); /* each exactly once */
    CHECK_INT(atomic_load(&max_depth), 1);
}

/* ---- Under the Artwork Pipeline ------------------------------------------- */

typedef struct wrapped {
    void (*done)(void *, bs_http_response *);
    void *ctx;
} wrapped;

static void wrapped_done(void *ctx, bs_http_response *r)
{
    wrapped w = *(wrapped *)ctx;
    free(ctx);
    count_depth();
    atomic_fetch_add(&dones, 1);
    w.done(w.ctx, r);
    depth--;
}

/* The pipeline's download function: the real network thread, counted. */
static void net_fetch(void *ctx, const bs_http_request *request, void (*done)(void *, bs_http_response *),
                      void *done_ctx)
{
    (void)ctx;
    wrapped *w = bs_xcalloc(1, sizeof *w);
    *w = (wrapped){done, done_ctx};
    atomic_fetch_add(&submits, 1);
    bs_net_submit(request, "image/*", wrapped_done, w);
}

static void test_destroying_the_pipeline_with_thousands_waiting_starts_no_more_downloads(void)
{
    reset_counts();
    char *art_dir = osfile_test_temp_dir();
    bs_artwork *art = bs_artwork_create(&(bs_artwork_options){.art_dir = art_dir, .workers = 2, .fetch = net_fetch});
    CHECK(art != NULL);
    if (!art) {
        free(art_dir);
        return;
    }
    const bs_artwork_port *p = bs_artwork_port_of(art);
    /* A first sync on an empty cache: every image waits behind four. */
    p->set_paused(p->self, true);
    for (int i = 0; i < WAITING; i++) {
        char *h = bs_xasprintf("radarr:%d:clearlogo:1", i);
        char *url = bs_xasprintf("http://127.0.0.1:%d/%d", port, i);
        p->request(p->self, &(bs_artwork_job){.handle = h, .role = BS_ARTWORK_CLEARLOGO, .url = url});
        free(h);
        free(url);
    }
    bs_artwork_wait_idle(art); /* all checked; the downloads wait (paused) */
    p->set_paused(p->self, false);
    CHECK_INT(atomic_load(&submits), 4);
    bs_artwork_destroy(art); /* the Household quits */
    CHECK_INT(atomic_load(&submits), 4);
    CHECK_INT(atomic_load(&dones), 4);
    CHECK_INT(atomic_load(&max_depth), 1);
    osfile_test_remove_dir(art_dir);
    free(art_dir);
}

/* ---- A worker part way into a submit at destroy (PL-4) --------------------- */

static atomic_int fetch_calls, mid_submit;

/* As net_fetch, but the fourth download's worker stops for 300 ms first:
 * the window between a worker taking a download and submitting it, which
 * is microseconds in the real pipeline, widened. */
static void slow_net_fetch(void *ctx, const bs_http_request *request, void (*done)(void *, bs_http_response *),
                           void *done_ctx)
{
    if (atomic_fetch_add(&fetch_calls, 1) + 1 == 4) {
        atomic_store(&mid_submit, 1);
        nanosleep(&(struct timespec){0, 300 * 1000000L}, NULL);
    }
    net_fetch(ctx, request, done, done_ctx);
}

static void test_destroying_the_pipeline_mid_submit_leaves_no_download_behind(void)
{
    reset_counts();
    atomic_store(&fetch_calls, 0);
    atomic_store(&mid_submit, 0);
    char *art_dir = osfile_test_temp_dir();
    bs_artwork *art =
        bs_artwork_create(&(bs_artwork_options){.art_dir = art_dir, .workers = 2, .fetch = slow_net_fetch});
    CHECK(art != NULL);
    if (!art) {
        free(art_dir);
        return;
    }
    const bs_artwork_port *p = bs_artwork_port_of(art);
    /* A first sync on an empty cache, quit at once: requests unchecked,
     * downloads waiting, three in flight and a fourth being submitted. */
    for (int i = 0; i < 200; i++) {
        char *h = bs_xasprintf("radarr:%d:clearlogo:1", i);
        char *url = bs_xasprintf("http://127.0.0.1:%d/%d", port, i);
        p->request(p->self, &(bs_artwork_job){.handle = h, .role = BS_ARTWORK_CLEARLOGO, .url = url});
        free(h);
        free(url);
    }
    for (int i = 0; i < 5000 && !atomic_load(&mid_submit); i++)
        nanosleep(&(struct timespec){0, 1000000L}, NULL);
    CHECK(atomic_load(&mid_submit));
    bs_artwork_destroy(art); /* the Household quits */
    /* Every download's done came back before the pipeline was freed; one
     * left out would call into it later (at the latest at the final
     * shutdown below, a use-after-free under ASan). */
    CHECK(atomic_load(&submits) >= 4);
    CHECK_INT(atomic_load(&dones), atomic_load(&submits));
    osfile_test_remove_dir(art_dir);
    free(art_dir);
}

/* ---- After the final shutdown (PL-4) -------------------------------------- */

static atomic_int cancelled_dones;
static pthread_t submitter;
static atomic_bool on_submitter;

static void record(void *ctx, bs_http_response *r)
{
    (void)ctx;
    count_depth();
    atomic_fetch_add(&dones, 1);
    if (r->outcome == BS_HTTP_FAILED && r->error && strcmp(r->error, "cancelled") == 0)
        atomic_fetch_add(&cancelled_dones, 1);
    atomic_store(&on_submitter, pthread_equal(pthread_self(), submitter));
    bs_http_response_clear(r);
    depth--;
}

/* Last: nothing may start the network thread after this. */
static void test_a_submit_after_the_final_shutdown_is_cancelled_without_starting_the_thread(void)
{
    reset_counts();
    atomic_store(&cancelled_dones, 0);
    submitter = pthread_self();
    submit_one(record, NULL); /* starts the thread; held open, never answered */
    bs_curl_http_cleanup();   /* as cli.c does at exit */
    CHECK_INT(atomic_load(&dones), 1);
    CHECK_INT(atomic_load(&cancelled_dones), 1);

    submit_one(record, NULL);
    /* A started thread would hold it open (the socket never answers); the
     * cancellation comes back on this thread before the submit returns. */
    CHECK_INT(atomic_load(&dones), 2);
    CHECK_INT(atomic_load(&cancelled_dones), 2);
    CHECK(atomic_load(&on_submitter));

    /* A done that submits again, as the pipeline's did: one level deep. */
    atomic_store(&max_depth, 0);
    atomic_store(&left, WAITING);
    int before = atomic_load(&submits);
    submit_one(submit_next, NULL);
    CHECK_INT(atomic_load(&submits) - before, WAITING + 1);
    CHECK_INT(atomic_load(&dones) - 2, WAITING + 1);
    CHECK_INT(atomic_load(&max_depth), 1);
}

/* ---- Two threads submitting after the final shutdown (Codex R2N-2) -------- */

#define LATE_ROUNDS 20000

typedef struct late_ctx {
    pthread_t submitter;
    bool done, wrong_thread;
} late_ctx;

typedef struct late_thread {
    pthread_barrier_t *start;
    int early, wrong;
} late_thread;

static void late_done(void *ctx, bs_http_response *r)
{
    late_ctx *c = ctx;
    c->wrong_thread = !pthread_equal(pthread_self(), c->submitter);
    c->done = true;
    bs_http_response_clear(r);
}

/* Each submit's `done` must have run, on this thread, when it returns;
 * the other thread's cancel loop must never take it. */
static void *late_submitter(void *arg)
{
    late_thread *lt = arg;
    bs_http_request q = {.url = "http://127.0.0.1:1/late", .timeout_ms = 60000};
    pthread_barrier_wait(lt->start);
    for (int i = 0; i < LATE_ROUNDS; i++) {
        late_ctx *c = bs_xcalloc(1, sizeof *c);
        c->submitter = pthread_self();
        bs_net_submit(&q, "image/*", late_done, c);
        if (!c->done) {
            lt->early++;
            continue; /* leaked: the other thread may still call into it */
        }
        lt->wrong += c->wrong_thread;
        free(c);
    }
    return NULL;
}

/* After the one above (the final shutdown has run). */
static void test_two_threads_submitting_after_the_final_shutdown_each_cancel_their_own(void)
{
    pthread_barrier_t start;
    pthread_barrier_init(&start, NULL, 2);
    late_thread a = {.start = &start}, b = {.start = &start};
    pthread_t ta, tb;
    pthread_create(&ta, NULL, late_submitter, &a);
    pthread_create(&tb, NULL, late_submitter, &b);
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    pthread_barrier_destroy(&start);
    CHECK_INT(a.early + b.early, 0);
    CHECK_INT(a.wrong + b.wrong, 0);
}

int main(void)
{
    listener = cli_os_listen(&port);
    RUN(test_a_submit_from_a_cancelled_done_is_cancelled_one_level_deep);
    RUN(test_destroying_the_pipeline_with_thousands_waiting_starts_no_more_downloads);
    RUN(test_destroying_the_pipeline_mid_submit_leaves_no_download_behind);
    RUN(test_a_submit_after_the_final_shutdown_is_cancelled_without_starting_the_thread);
    RUN(test_two_threads_submitting_after_the_final_shutdown_each_cancel_their_own);
    cli_os_close(listener);
    return test_report();
}
