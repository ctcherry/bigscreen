/* The network thread over a slow local source (finding PL-5, code-review
 * ticket 17): a request's timeout runs from when it is sent, not from when
 * it was submitted, and stopping ends every waiting request exactly once.
 * Drives the real network thread (net_curl.c) against the CLI harness's
 * fake source, which answers one connection at a time after a delay. */
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "../cli/cli_harness.h"
#include "../cli/cli_harness_os.h"
#include "core/util.h"
#include "platform/http_curl.h"
#include "platform/net_curl.h"

#define KEY "a1b2c3d4e5f60718293a4b5c6d7e8f90"

static cli_env *env;
static cli_source *source;
static char *url;

static atomic_int dones, oks, timeouts, cancelled, others;

static void reset_counts(void)
{
    atomic_store(&dones, 0);
    atomic_store(&oks, 0);
    atomic_store(&timeouts, 0);
    atomic_store(&cancelled, 0);
    atomic_store(&others, 0);
}

static void count(void *ctx, bs_http_response *r)
{
    (void)ctx;
    if (r->outcome == BS_HTTP_OK && r->status == 200)
        atomic_fetch_add(&oks, 1);
    else if (r->outcome == BS_HTTP_TIMEOUT)
        atomic_fetch_add(&timeouts, 1);
    else if (r->outcome == BS_HTTP_FAILED && r->error && strcmp(r->error, "cancelled") == 0)
        atomic_fetch_add(&cancelled, 1);
    else
        atomic_fetch_add(&others, 1);
    bs_http_response_clear(r);
    atomic_fetch_add(&dones, 1); /* last: the test reads the others after it */
}

static void submit(int timeout_ms)
{
    bs_net_submit(&(bs_http_request){.url = url, .api_key = KEY, .timeout_ms = timeout_ms}, "application/json",
                  count, NULL);
}

static void wait_for_dones(int n, int timeout_ms)
{
    for (int waited = 0; atomic_load(&dones) < n && waited < timeout_ms; waited += 10)
        cli_os_sleep_ms(10);
}

static void test_a_requests_timeout_starts_when_it_is_sent(void)
{
    reset_counts();
    cli_source_set_delay_ms(source, 50);
    /* 60 at once: one at a time they take 3 s, longer than each one's 2 s.
     * Handed to libcurl all at once, those past the 40th time out unsent. */
    for (int i = 0; i < 60; i++)
        submit(2000);
    wait_for_dones(60, 30000);
    CHECK_INT(atomic_load(&dones), 60);
    CHECK_INT(atomic_load(&oks), 60);
    CHECK_INT(atomic_load(&timeouts), 0);
    CHECK_INT(atomic_load(&others), 0);
    bs_net_shutdown();
}

/* Last: the final shutdown, after which nothing starts the thread again. */
static void test_shutdown_ends_every_waiting_request_once(void)
{
    reset_counts();
    cli_source_set_delay_ms(source, 200);
    for (int i = 0; i < 40; i++)
        submit(60000);
    bs_curl_http_cleanup(); /* the Household quits */
    CHECK_INT(atomic_load(&dones), 40);
    CHECK_INT(atomic_load(&oks) + atomic_load(&cancelled), 40);
    CHECK_INT(atomic_load(&others), 0);
    cli_os_sleep_ms(300); /* a second `done` for any of them would come now */
    CHECK_INT(atomic_load(&dones), 40);
}

int main(void)
{
    env = cli_env_new();
    source = cli_source_start(env, KEY);
    cli_source_route(source, "/api/v3/x", 200, "{}");
    url = bs_xasprintf("%s/api/v3/x", cli_source_url(source));
    RUN(test_a_requests_timeout_starts_when_it_is_sent);
    RUN(test_shutdown_ends_every_waiting_request_once);
    free(url);
    cli_source_set_delay_ms(source, 0);
    cli_env_free(env);
    return test_report();
}
