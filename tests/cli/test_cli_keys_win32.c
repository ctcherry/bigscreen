/* `bigscreen keys` on Windows, where there is always a display (Wine's
 * null driver too): its window opens, and closing it (WM_CLOSE, as Alt+F4
 * or End task) ends it with exit 0. Also proves the harness's
 * cli_proc_close. Whether a real key press shows is on the hardware
 * checklist. */
#include <stdlib.h>

#include "../test.h"
#include "cli_harness.h"

static void test_keys_opens_and_closes_on_wm_close(void)
{
    cli_env *env = cli_env_new();
    env->no_display = false; /* the real (null) driver, not SDL's dummy */
    cli_proc *p = cli_spawn(env, NULL, NULL, "keys", NULL);
    CHECK(cli_wait_for(cli_proc_out_path(p), "bigscreen keys: press keys", 15000));
    cli_proc_close(p);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 0);
    CHECK_NOT_CONTAINS(r.out, "couldn't open its window");
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_keys_opens_and_closes_on_wm_close);
    return test_report();
}
