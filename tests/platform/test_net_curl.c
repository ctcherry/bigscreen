/* The network thread over a slow local source (finding PL-5, code-review
 * ticket 17): a request's timeout runs from when it is sent, not from when
 * it was submitted, and stopping ends every waiting request exactly once.
 * And the port's answers per loop turn (finding X-3): a turn's drains
 * deliver no more than its budget. Drives the real network thread
 * (net_curl.c, http_curl.c) against the CLI harness's fake source, which
 * answers one connection at a time after a delay. */
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "../cli/cli_harness.h"
#include "../cli/cli_harness_os.h"
#include "core/util.h"
#include "platform/http_curl.h"
#include "platform/net_curl.h"
#include "platform/net_os.h"
#include "compat.h"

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

/* ---- Answers per loop turn (X-3) ------------------------------------------- */

#define ANSWERS 6

static atomic_int wakes;
static int delivered[ANSWERS]; /* by id: how many times each came */
static int delivered_total;
static bool bad_answer;

static void count_wake(void) { atomic_fetch_add(&wakes, 1); }

static void on_answer(void *ctx, uint64_t id, bs_http_response *r)
{
    (void)ctx;
    if (id < ANSWERS)
        delivered[id]++;
    else
        bad_answer = true;
    if (r->outcome != BS_HTTP_OK || r->status != 200)
        bad_answer = true;
    delivered_total++;
}

/* Starts ANSWERS quick requests through the port and waits until every
 * answer is queued (one wake each), so each drain below sees them all. */
static void start_answers(void)
{
    memset(delivered, 0, sizeof delivered);
    delivered_total = 0;
    bad_answer = false;
    atomic_store(&wakes, 0);
    cli_source_set_delay_ms(source, 0);
    bs_curl_http_set_wake(count_wake);
    const bs_http_port *http = bs_curl_http();
    for (uint64_t id = 0; id < ANSWERS; id++)
        http->start(http->self, &(bs_http_request){.url = url, .api_key = KEY, .timeout_ms = 10000}, id);
    for (int waited = 0; atomic_load(&wakes) < ANSWERS && waited < 10000; waited += 5)
        cli_os_sleep_ms(5);
    CHECK_INT(atomic_load(&wakes), ANSWERS);
}

static void check_each_came_once(void)
{
    CHECK_INT(delivered_total, ANSWERS);
    for (int i = 0; i < ANSWERS; i++)
        CHECK_INT(delivered[i], 1);
    CHECK(!bad_answer);
}

/* First: before any turn has begun (--sync-once never begins one). */
static void test_without_a_turn_the_drain_is_unlimited(void)
{
    start_answers();
    bs_curl_http_wait();
    CHECK_INT((int)bs_curl_http_drain(on_answer, NULL), ANSWERS);
    check_each_came_once();
    bs_curl_http_set_wake(NULL);
}

static void test_a_turn_delivers_no_more_than_its_budget(void)
{
    start_answers();
    size_t most = 0;
    int turns = 0, second_drains_with_answers = 0;
    while (delivered_total < ANSWERS && turns < 100) {
        bs_curl_http_wait();
        CHECK(bs_curl_http_begin_turn(2)); /* answers are waiting */
        turns++;
        size_t n = bs_curl_http_drain(on_answer, NULL);
        if (n > most)
            most = n;
        /* The turn's budget is spent: another drain in it gives nothing. */
        if (n == 2 && bs_curl_http_drain(on_answer, NULL) != 0)
            second_drains_with_answers++;
    }
    CHECK_INT((int)most, 2);
    CHECK_INT(turns, ANSWERS / 2);
    CHECK_INT(second_drains_with_answers, 0);
    CHECK(!bs_curl_http_begin_turn(2)); /* nothing left waiting */
    check_each_came_once();
    bs_curl_http_set_wake(NULL);
}

/* ---- A request's timeout (PL-5) -------------------------------------------- */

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

/* ---- A request's own body limit (PL-1) ---------------------------------------- */

/* An image download says how large a reply may be (32 MB, not the
 * catalog's 256 MB): a larger one fails as too large. */
static void test_a_request_may_set_a_smaller_body_limit(void)
{
    cli_source_set_delay_ms(source, 0);
    char *big_url = bs_xasprintf("%s/api/v3/big", cli_source_url(source));
    bs_http_response r = {0};
    bs_net_get(&(bs_http_request){.url = big_url, .api_key = KEY, .timeout_ms = 10000, .max_body = 1000}, "image/*",
               &r);
    CHECK_INT(r.outcome, BS_HTTP_FAILED);
    CHECK_STR(r.error, "reply too large");
    bs_http_response_clear(&r);
    bs_net_get(&(bs_http_request){.url = big_url, .api_key = KEY, .timeout_ms = 10000, .max_body = 5000}, "image/*",
               &r);
    CHECK_INT(r.outcome, BS_HTTP_OK);
    CHECK_INT(r.body_len, 4000);
    bs_http_response_clear(&r);
    bs_net_get(&(bs_http_request){.url = big_url, .api_key = KEY, .timeout_ms = 10000}, "image/*", &r);
    CHECK_INT(r.outcome, BS_HTTP_OK); /* 0: the adapter's own limit */
    bs_http_response_clear(&r);
    free(big_url);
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

/* XC-10, PL-21: a socket error reads as words on both OSes. On Windows it
 * is a Winsock code, which strerror called "Unknown error"; it is worded
 * as glibc words its errno twin. */
static void test_socket_errors_read_as_words(void)
{
    char buf[64];
    CHECK_STR(bs_net_os_strerror(BS_SOCKERR_TIMEDOUT, buf), "Connection timed out");
    CHECK_STR(bs_net_os_strerror(BS_SOCKERR_CONNRESET, buf), "Connection reset by peer");
    CHECK_STR(bs_net_os_strerror(BS_SOCKERR_CONNREFUSED, buf), "Connection refused");
    const char *other = bs_net_os_strerror(99999, buf);
    CHECK(other && other[0]);
}

int main(void)
{
    env = cli_env_new();
    source = cli_source_start(env, KEY);
    cli_source_route(source, "/api/v3/x", 200, "{}");
    char *big = bs_xmalloc(4001);
    memset(big, 'x', 4000);
    big[4000] = '\0';
    cli_source_route(source, "/api/v3/big", 200, big);
    free(big);
    url = bs_xasprintf("%s/api/v3/x", cli_source_url(source));
    RUN(test_without_a_turn_the_drain_is_unlimited);
    RUN(test_a_turn_delivers_no_more_than_its_budget);
    RUN(test_a_requests_timeout_starts_when_it_is_sent);
    RUN(test_a_request_may_set_a_smaller_body_limit);
    RUN(test_shutdown_ends_every_waiting_request_once);
    RUN(test_socket_errors_read_as_words);
    free(url);
    cli_source_set_delay_ms(source, 0);
    cli_env_free(env);
    return test_report();
}
