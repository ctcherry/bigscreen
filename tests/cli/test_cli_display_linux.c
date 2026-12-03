/* The real `bigscreen` against a fake compositor (Linux only):
 * `display-modes` and the start-up backstop, through the binary's own
 * adapter, backend and display library. The compositor is a thread in this
 * test (tests/platform/fake_compositor.h) on <env's runtime dir>/wayland-fake;
 * the child gets WAYLAND_DISPLAY=wayland-fake and the env's own
 * XDG_RUNTIME_DIR, so nothing reaches the real compositor.
 *
 * A plain launch uses SDL's dummy video driver (env->no_display): the fake
 * has no wl_compositor, and SDL's Wayland driver (libdecor) crashes on a
 * compositor without one (design D-display-tests, section 1, finding 6). */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../test.h"
#include "cli_harness.h"
#include "fake_compositor.h"

/* The TV: 3840x2160 at 60 (preferred), 59.94, 24 and 23.976. */
static const fc_mode TV[] = {
    {.width = 3840, .height = 2160, .refresh_mhz = 60000, .preferred = true, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 59940, .preferred = false, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 24000, .preferred = false, .interlaced = false},
    {.width = 3840, .height = 2160, .refresh_mhz = 23976, .preferred = false, .interlaced = false},
};

static const char *const WITH_COMPOSITOR[] = {"WAYLAND_DISPLAY=wayland-fake", NULL};

static fc *start_compositor(const cli_env *env, int current)
{
    char *sock = bs_path_join(BS_PATH_POSIX, env->runtime_dir, "wayland-fake");
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    fc_output_add(c, "HDMI-A-2", "Sony", "TV", 1, TV, 4, current);
    free(sock);
    return c;
}

static char *write_marker(cli_env *env, int refresh_mhz)
{
    char *text = bs_xasprintf("version=1\noutput=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=%d\n", refresh_mhz);
    char *path = cli_env_write(env, "home/.cache/bigscreen/display-mode", text, 0600);
    free(text);
    return path;
}

static void test_display_modes_lists_the_outputs_and_no_marker(void)
{
    cli_env *env = cli_env_new();
    fc *c = start_compositor(env, 0);
    cli_result r = cli_proc_wait(cli_spawn(env, NULL, WITH_COMPOSITOR, "display-modes", NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "Output management: KDE (kde_output_management_v2 v22)");
    CHECK_CONTAINS(r.out, "HDMI-A-2 (Sony TV), enabled, priority 1: bigscreen switches this one");
    CHECK_CONTAINS(r.out, "   3840 x 2160  @   60.000 Hz  current  preferred\n");
    CHECK_CONTAINS(r.out, "   3840 x 2160  @   23.976 Hz\n");
    CHECK_CONTAINS(r.out,
                   "  Rates bigscreen can switch to at 3840x2160: 23.976 yes, 24 yes, 25 no, 29.97 no, 50 no, 59.94 yes, "
                   "60 yes");
    CHECK_CONTAINS(r.out, "Display-mode marker: none (");
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).clients, 1);
    CHECK_INT(fc_counts_now(c).applies, 0);
    cli_result_free(&r);
    fc_stop(c);
    cli_env_free(env);
}

static void test_display_modes_shows_a_leftover_marker_and_changes_nothing(void)
{
    cli_env *env = cli_env_new();
    fc *c = start_compositor(env, 3);
    char *marker = write_marker(env, 60000);
    char *before = cli_read_file(marker);
    cli_result r = cli_proc_wait(cli_spawn(env, NULL, WITH_COMPOSITOR, "display-modes", NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "   3840 x 2160  @   23.976 Hz  current\n");
    CHECK_CONTAINS(r.out, ", put HDMI-A-2 back to 3840x2160@60.000 Hz. bigscreen restores it when it exits, or at "
                          "the next start.");
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 0);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 23976);
    char *after = cli_read_file(marker);
    CHECK(before && after && strcmp(before, after) == 0);
    free(before);
    free(after);
    cli_result_free(&r);
    free(marker);
    fc_stop(c);
    cli_env_free(env);
}

/* The app's own backstop: a killed run left the TV at 23.976 and a marker
 * for 60. A plain launch puts it back before it opens its window (which it
 * can't, on the dummy driver). */
static void test_bigscreen_puts_a_leftover_mode_back_before_its_window(void)
{
    cli_env *env = cli_env_new();
    env->no_display = true; /* SDL's dummy driver: the fake has no wl_compositor */
    cli_env_write_config(env, "[sonarr]\nurl = \"http://127.0.0.1:9\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n",
                         0600);
    fc *c = start_compositor(env, 3);
    char *marker = write_marker(env, 60000);
    cli_result r = cli_proc_wait(cli_spawn(env, NULL, WITH_COMPOSITOR, NULL));
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "bigscreen couldn't open its window");
    char *log = cli_read_file(env->log_path);
    CHECK_CONTAINS(log ? log : "", "display: at startup: put HDMI-A-2 back to 3840x2160@60.000 Hz; marker deleted");
    free(log);
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK_INT(fc_apply_at(c, 0).refresh_mhz, 60000);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
    CHECK(access(marker, F_OK) != 0);
    cli_result_free(&r);
    free(marker);
    fc_stop(c);
    cli_env_free(env);
}

/* An interlaced mode (KDE device v24+) is marked as one in the list. */
static void test_display_modes_marks_an_interlaced_mode(void)
{
    cli_env *env = cli_env_new();
    char *sock = bs_path_join(BS_PATH_POSIX, env->runtime_dir, "wayland-fake");
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    free(sock);
    const fc_mode modes[] = {
        {.width = 1920, .height = 1080, .refresh_mhz = 60000, .preferred = true, .interlaced = false},
        {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = true},
        {.width = 1920, .height = 1080, .refresh_mhz = 50000, .preferred = false, .interlaced = false},
    };
    fc_output_add(c, "HDMI-A-1", "LG", "TV", 1, modes, 3, 0);
    cli_result r = cli_proc_wait(cli_spawn(env, NULL, WITH_COMPOSITOR, "display-modes", NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.out, "   1920 x 1080  @   60.000 Hz  current  preferred\n");
    CHECK_CONTAINS(r.out, "   1920 x 1080  @   50.000 Hz  interlaced\n");
    CHECK_CONTAINS(r.out, "   1920 x 1080  @   50.000 Hz\n");
    cli_result_free(&r);
    fc_stop(c);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_display_modes_lists_the_outputs_and_no_marker);
    RUN(test_display_modes_shows_a_leftover_marker_and_changes_nothing);
    RUN(test_bigscreen_puts_a_leftover_mode_back_before_its_window);
    RUN(test_display_modes_marks_an_interlaced_mode);
    return test_report();
}
