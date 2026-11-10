/* `bigscreen display-modes` on Windows: it lists the Displays Wine's null
 * driver reports (one fake monitor) with their modes and the leftover
 * marker, and changes nothing. That the real Displays and exact rates show
 * on winbox (KYREL-AVR, not \\.\DISPLAYV1) is on the hardware
 * checklist (W8). */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "cli_harness.h"
#include "cli_harness_os.h"

static void test_display_modes_lists_the_displays_and_no_marker(void)
{
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, "display-modes", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "Output management: Windows");
    CHECK_CONTAINS(r.out, "(\\\\.\\DISPLAY");
    CHECK_CONTAINS(r.out, ": bigscreen switches this one");
    CHECK_CONTAINS(r.out, "  current");
    CHECK_CONTAINS(r.out, "Rates bigscreen can switch to at ");
    char *marker = bs_path_join(cli_path_style(), env->cache_dir, "display-mode");
    char *shown = cli_display_path(marker);
    char *line = bs_xasprintf("Display-mode marker: none (%s)", shown);
    CHECK_CONTAINS(r.out, line);
    free(line);
    free(shown);
    free(marker);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_display_modes_shows_a_leftover_marker_and_keeps_it(void)
{
    cli_env *env = cli_env_new();
    cli_mkdirs(env->cache_dir);
    char *marker = bs_path_join(cli_path_style(), env->cache_dir, "display-mode");
    const char *text = "version=1\ndisplay=KYREL-AVR\nwidth=1920\nheight=1080\nrefresh_mhz=60000\n";
    cli_write_file(marker, text, 0600);
    cli_result r = cli_run(env, "display-modes", NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "put KYREL-AVR back to 1920x1080@60.000 Hz");
    char *after = cli_read_file(marker);
    CHECK(after != NULL && strcmp(after, text) == 0); /* read-only */
    free(after);
    free(marker);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_display_modes_says_when_the_named_display_is_missing(void)
{
    cli_env *env = cli_env_new();
    const char *const extra[] = {"BIGSCREEN_OUTPUT=No Such TV", NULL};
    cli_proc *p = cli_spawn(env, NULL, extra, "display-modes", NULL);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "No Display called \"No Such TV\"");
    CHECK_NOT_CONTAINS(r.out, "bigscreen switches this one");
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_display_modes_lists_the_displays_and_no_marker);
    RUN(test_display_modes_shows_a_leftover_marker_and_keeps_it);
    RUN(test_display_modes_says_when_the_named_display_is_missing);
    return test_report();
}
