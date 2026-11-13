/* The network thread's per-host FIFO (finding PL-5, code-review ticket 17):
 * at most four requests at a time to one host, oldest first, a busy host
 * not holding back another. Pure: no libcurl, no threads. */
#include <stdint.h>
#include <stdlib.h>

#include "../test.h"
#include "platform/net_queue.h"

#define ITEM(n) ((void *)(uintptr_t)(n))

static void test_one_host_starts_four_at_a_time_oldest_first(void)
{
    bs_net_queue *q = bs_net_queue_new(4);
    for (int i = 1; i <= 6; i++)
        bs_net_queue_push(q, "http://sonarr.test:8989", ITEM(i));
    for (int i = 1; i <= 4; i++)
        CHECK(bs_net_queue_start(q) == ITEM(i));
    CHECK(bs_net_queue_start(q) == NULL);
    bs_net_queue_ended(q, "http://sonarr.test:8989");
    CHECK(bs_net_queue_start(q) == ITEM(5));
    CHECK(bs_net_queue_start(q) == NULL);
    CHECK(bs_net_queue_pop(q) == ITEM(6));
    bs_net_queue_free(q);
}

static void test_a_full_host_does_not_hold_back_another(void)
{
    bs_net_queue *q = bs_net_queue_new(4);
    for (int i = 1; i <= 5; i++)
        bs_net_queue_push(q, "http://sonarr.test:8989", ITEM(i));
    bs_net_queue_push(q, "http://radarr.test:7878", ITEM(6));
    for (int i = 1; i <= 4; i++)
        CHECK(bs_net_queue_start(q) == ITEM(i));
    CHECK(bs_net_queue_start(q) == ITEM(6)); /* B's, past A's fifth */
    CHECK(bs_net_queue_start(q) == NULL);
    bs_net_queue_ended(q, "http://radarr.test:7878"); /* B's slot: A still full */
    CHECK(bs_net_queue_start(q) == NULL);
    bs_net_queue_ended(q, "http://sonarr.test:8989");
    CHECK(bs_net_queue_start(q) == ITEM(5));
    bs_net_queue_free(q);
}

static void test_pop_gives_what_waits_oldest_first_and_takes_no_slot(void)
{
    bs_net_queue *q = bs_net_queue_new(1);
    bs_net_queue_push(q, "http://a", ITEM(1));
    bs_net_queue_push(q, "http://b", ITEM(2));
    bs_net_queue_push(q, "http://a", ITEM(3));
    CHECK(bs_net_queue_pop(q) == ITEM(1));
    CHECK(bs_net_queue_pop(q) == ITEM(2));
    /* Neither pop took a slot: a's one slot is still free. */
    CHECK(bs_net_queue_start(q) == ITEM(3));
    CHECK(bs_net_queue_pop(q) == NULL);
    bs_net_queue_push(q, "http://a", ITEM(4));
    CHECK(bs_net_queue_start(q) == NULL); /* a's slot is taken by 3 */
    CHECK(bs_net_queue_pop(q) == ITEM(4));
    CHECK(bs_net_queue_pop(q) == NULL);
    bs_net_queue_free(q);
}

static void test_the_host_key_is_scheme_host_and_port(void)
{
    char *k = bs_net_queue_host("HTTP://Sonarr.Test:8989/api/v3/x?y");
    CHECK_STR(k, "http://sonarr.test:8989");
    free(k);
    k = bs_net_queue_host("http://h");
    CHECK_STR(k, "http://h");
    free(k);
    k = bs_net_queue_host("https://Radarr.test?apikey#x");
    CHECK_STR(k, "https://radarr.test");
    free(k);
}

int main(void)
{
    RUN(test_one_host_starts_four_at_a_time_oldest_first);
    RUN(test_a_full_host_does_not_hold_back_another);
    RUN(test_pop_gives_what_waits_oldest_first_and_takes_no_slot);
    RUN(test_the_host_key_is_scheme_host_and_port);
    return test_report();
}
