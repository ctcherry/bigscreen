/* Stopping the network thread with thousands of art downloads waiting
 * (finding XC-3, code-review ticket 04). Each cancelled download used to
 * start the next waiting one from inside its own `done`, and the network
 * thread cancelled that one inline, so its stack grew one level per
 * waiting download until it overflowed. Drives the real network thread
 * (net_curl.c), first on its own and then under the real Artwork Pipeline,
 * with downloads held open by a local socket that never answers, and
 * counts how deep the `done` callbacks nest. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "../test.h"
#include "../cli/cli_harness_os.h"
#include "core/util.h"
#include "platform/artwork.h"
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

int main(void)
{
    listener = cli_os_listen(&port);
    RUN(test_a_submit_from_a_cancelled_done_is_cancelled_one_level_deep);
    RUN(test_destroying_the_pipeline_with_thousands_waiting_starts_no_more_downloads);
    cli_os_close(listener);
    return test_report();
}
