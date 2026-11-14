/* The single-instance policy (src/platform/instance.c) over a fake
 * instance_os.h defined here: no lock, socket or window message, so it runs
 * the same on every OS (under Wine for Windows). */
#include <stdio.h>
#include <string.h>

#include "../test.h"
#include "platform/instance.h"

/* The fake OS layer: the listener's callback is kept so a test can play a
 * second launch's request. */
static void (*listener)(const char *token);

bs_instance_lock bs_instance_os_lock_try(char *note, size_t size)
{
    snprintf(note, size, "%s", "");
    return BS_INSTANCE_LOCK_ACQUIRED;
}
void bs_instance_os_lock_release(void) {}
bs_instance_raise bs_instance_os_raise_send(int timeout_ms)
{
    (void)timeout_ms;
    return BS_INSTANCE_RAISE_NO_ANSWER;
}
const char *bs_instance_os_raise_endpoint(void) { return "fake"; }
bool bs_instance_os_raise_listen_start(void (*cb)(const char *token))
{
    listener = cb;
    return true;
}
void bs_instance_os_raise_listen_stop(void) { listener = NULL; }
void bs_instance_os_raise_endpoint_remove(void) {}
bool bs_instance_os_paths(bs_paths *out)
{
    (void)out;
    return false; /* bs_instance_say writes to stderr only */
}
void bs_instance_os_sleep_ms(int ms) { (void)ms; }

static int wakes;
static void count_wake(void) { wakes++; }

/* Codex R2L-1 (ticket 207): a request that comes between listen_start
 * (bs_app_os_start) and set_wake (bs_workers_start) wakes the loop once the
 * wake is set, so the loop takes it on its BS_WAKE_RAISE. */
static void test_a_request_before_the_wake_is_set_wakes_once_set(void)
{
    char token[BS_INSTANCE_TOKEN_MAX];
    CHECK(bs_instance_listen_start());
    CHECK(listener != NULL);
    wakes = 0;
    listener("t");
    CHECK_INT(wakes, 0);
    bs_instance_set_wake(count_wake);
    CHECK_INT(wakes, 1);
    CHECK(bs_instance_take(token));
    CHECK_STR(token, "t");
    CHECK(!bs_instance_take(token));
    bs_instance_set_wake(NULL);
    bs_instance_listen_stop();
}

/* Nothing pending: setting the wake doesn't wake; a later request does. */
static void test_setting_the_wake_with_nothing_pending_does_not_wake(void)
{
    char token[BS_INSTANCE_TOKEN_MAX];
    CHECK(bs_instance_listen_start());
    wakes = 0;
    bs_instance_set_wake(count_wake);
    CHECK_INT(wakes, 0);
    listener("");
    CHECK_INT(wakes, 1);
    CHECK(bs_instance_take(token));
    CHECK_STR(token, "");
    bs_instance_set_wake(NULL);
    listener("u"); /* no wake set: kept for later */
    CHECK_INT(wakes, 1);
    CHECK(bs_instance_take(token));
    CHECK_STR(token, "u");
    bs_instance_listen_stop();
}

int main(void)
{
    RUN(test_a_request_before_the_wake_is_set_wakes_once_set);
    RUN(test_setting_the_wake_with_nothing_pending_does_not_wake);
    return test_report();
}
