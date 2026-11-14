/* libmpv opened on first use (src/ui/mpv_lazy.c): nothing is loaded until
 * mpv_create, which then finds the library the way the load-time import
 * did, and the handle works. Built as test_mpv_lazy_preload (its own process: the library
 * opens once per process), bs_mpv_lazy_preload opens it on a thread of its
 * own before any mpv_* call (ticket 226). No window and no playback. */
#include "../test.h"

#include <mpv/client.h>
#include <pthread.h> /* nanosleep under MinGW */
#include <string.h>
#include <time.h>

#include "ui/mpv_lazy.h"

#ifndef BS_TEST_MPV_LAZY_PRELOAD
static void test_mpv_create_opens_libmpv_on_first_use(void)
{
    mpv_handle *mpv = mpv_create();
    CHECK(mpv != NULL);
    if (!mpv)
        return;
    CHECK((mpv_client_api_version() >> 16) == 2);
    CHECK(mpv_set_option_string(mpv, "idle", "yes") == 0);
    CHECK_STR(mpv_error_string(MPV_ERROR_SUCCESS), "success");
    mpv_terminate_destroy(mpv);
}
#endif

#ifdef BS_TEST_MPV_LAZY_PRELOAD
static void test_preload_opens_libmpv_before_any_call_on_this_thread(void)
{
    CHECK(!bs_mpv_lazy_tried());
    bs_mpv_lazy_preload();
    /* No mpv_* call here until the thread has opened it. */
    for (int i = 0; i < 1000 && !bs_mpv_lazy_tried(); i++)
        nanosleep(&(struct timespec){.tv_nsec = 10 * 1000 * 1000}, NULL);
    CHECK(bs_mpv_lazy_tried());
    bs_mpv_lazy_preload(); /* once: nothing more */
    mpv_handle *mpv = mpv_create();
    CHECK(mpv != NULL);
    if (!mpv)
        return;
    CHECK((mpv_client_api_version() >> 16) == 2);
    mpv_terminate_destroy(mpv);
}
#endif

int main(void)
{
#ifdef BS_TEST_MPV_LAZY_PRELOAD /* the test_mpv_lazy_preload build (tests/meson.build) */
    RUN(test_preload_opens_libmpv_before_any_call_on_this_thread);
#else
    RUN(test_mpv_create_opens_libmpv_on_first_use);
#endif
    return test_report();
}
