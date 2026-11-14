/* `bigscreen display-modes` on Linux (DC-12). The harness gives the child
 * no compositor ($XDG_RUNTIME_DIR is its own folder, with no Wayland
 * socket), which is the documented use over SSH: the command says it can't
 * reach one, exits 1, and still reports the leftover marker, the one thing
 * that can be read there. It changes nothing. Listing a compositor's
 * outputs waits for the fake compositor (DC-5); linuxbox checks it. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "cli_harness.h"
#include "cli_harness_os.h"

static void test_no_compositor_still_reports_no_marker(void)
{
    cli_env *env = cli_env_new();
    cli_result r = cli_run(env, "display-modes", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "can't reach a Wayland compositor");
    CHECK_CONTAINS(r.out, "no refresh-rate switching");
    char *marker = bs_path_join(cli_path_style(), env->cache_dir, "display-mode");
    char *line = bs_xasprintf("Display-mode marker: none (%s)", marker);
    CHECK_CONTAINS(r.out, line);
    free(line);
    free(marker);
    cli_result_free(&r);
    cli_env_free(env);
}

static void test_no_compositor_still_reports_a_leftover_marker_and_keeps_it(void)
{
    cli_env *env = cli_env_new();
    cli_mkdirs(env->cache_dir);
    char *marker = bs_path_join(cli_path_style(), env->cache_dir, "display-mode");
    const char *text = "version=1\ndisplay=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n";
    cli_write_file(marker, text, 0600);
    cli_result r = cli_run(env, "display-modes", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "put HDMI-A-2 back to 3840x2160@60.000 Hz");
    char *after = cli_read_file(marker);
    CHECK(after != NULL && strcmp(after, text) == 0); /* read-only */
    free(after);
    cli_result_free(&r);

    /* A marker from before the Display was recorded: the glossary's word. */
    const char *nameless = "version=1\nwidth=3840\nheight=2160\nrefresh_mhz=59940\n";
    cli_write_file(marker, nameless, 0600);
    r = cli_run(env, "display-modes", NULL);
    CHECK_CONTAINS(r.out, "put the default Display back to 3840x2160@59.940 Hz");
    cli_result_free(&r);

    cli_write_file(marker, "not a marker\n", 0600);
    r = cli_run(env, "display-modes", NULL);
    CHECK_CONTAINS(r.out, "is unreadable");
    CHECK_CONTAINS(r.out, "the next start deletes it");
    cli_result_free(&r);
    free(marker);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_no_compositor_still_reports_no_marker);
    RUN(test_no_compositor_still_reports_a_leftover_marker_and_keeps_it);
    return test_report();
}
