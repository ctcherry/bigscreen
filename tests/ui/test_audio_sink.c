/* The audio sink (src/ui/audio_sink.h, ticket 52c) without touching the
 * machine's audio: meson sets PULSE_SERVER to no server (and the test
 * refuses to release without it), so with libpulse the
 * library is opened on first use and every release answers exactly once,
 * "couldn't", also after the connection has failed (it connects again).
 * Without libpulse (Windows, audio_sink_none.c) there is no sink at all. */
#include "../test.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ui/audio_sink.h"

static atomic_int answers;
static atomic_bool last_closed;
static char last_note[sizeof ((bs_audio_sink_result *)0)->note];

static void done(void *ctx, const bs_audio_sink_result *r)
{
    (void)ctx;
    snprintf(last_note, sizeof last_note, "%s", r->note);
    atomic_store(&last_closed, r->closed);
    atomic_fetch_add(&answers, 1);
}

/* Waits up to 5 s for `n` answers in all. */
static bool wait_answers(int n)
{
    for (int i = 0; i < 500 && atomic_load(&answers) < n; i++)
        nanosleep(&(struct timespec){0, 10000000}, NULL);
    return atomic_load(&answers) >= n;
}

static void test_with_no_sound_server_each_release_answers_once_that_it_could_not(void)
{
    if (!bs_audio_sink_available()) {
        /* The stub (Windows, or no libpulse): nothing to connect to. */
        CHECK(bs_audio_sink_create(done, NULL) == NULL);
        return;
    }
    const char *server = getenv("PULSE_SERVER");
    CHECK(server && strstr(server, "nonexistent"));
    if (!server || !strstr(server, "nonexistent"))
        return; /* never suspend this machine's sinks */
    bs_audio_sink *s = bs_audio_sink_create(done, NULL);
    CHECK(bs_audio_sink_available() == (s != NULL));
    if (!s)
        return; /* no libpulse here: the Player keeps release_audio NULL */
    bs_audio_sink_release(s);
    CHECK(wait_answers(1));
    CHECK(!atomic_load(&last_closed));
    CHECK(last_note[0] != '\0');
    /* The failed connection is made again for the next release. */
    bs_audio_sink_release(s);
    CHECK(wait_answers(2));
    CHECK(!atomic_load(&last_closed));
    nanosleep(&(struct timespec){0, 100000000}, NULL);
    CHECK_INT(atomic_load(&answers), 2);
    bs_audio_sink_destroy(s);
}

int main(void)
{
    RUN(test_with_no_sound_server_each_release_answers_once_that_it_could_not);
    return test_report();
}
