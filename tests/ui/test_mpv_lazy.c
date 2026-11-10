/* libmpv opened on first use (src/ui/mpv_lazy.c): nothing is loaded until
 * mpv_create, which then finds the library the way the load-time import
 * did, and the handle works. No window and no playback. */
#include "../test.h"

#include <mpv/client.h>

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

int main(void)
{
    RUN(test_mpv_create_opens_libmpv_on_first_use);
    return test_report();
}
