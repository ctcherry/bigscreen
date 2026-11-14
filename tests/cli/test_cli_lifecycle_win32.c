/* The process lifecycle on Windows (ticket 16, ADR 0011): the session's
 * end is never blocked, and WM_ENDSESSION saves and puts the Display back
 * before it returns; WM_CLOSE still closes as before; a crash ends
 * bigscreen at once with no error dialog, and the next start's backstop
 * deletes the marker it left. The messages are sent as Windows sends them
 * at log off (SendMessageTimeoutW to the window), first to the real
 * instance layer in the fake app (fake_instance_app.c), then to the real
 * bigscreen on Wine's null driver. A real sign-out, a film's Resume Point
 * and Windows putting the mode back after a crash are on the hardware
 * checklist (W9, W10). */
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "../test.h"
#include "cli_harness.h"
#include "cli_harness_os.h"
#include "cli_harness_win32.h"

#define SEND_TIMEOUT_MS 20000

static const char *env_bin(const char *name)
{
    const char *bin = getenv(name);
    if (!bin) {
        fprintf(stderr, "%s is not set (meson does this)\n", name);
        exit(99);
    }
    return bin;
}

static char *read_or_empty(const char *path)
{
    char *text = cli_read_file(path);
    return text ? text : bs_xstrdup("");
}

/* Where `needle` first appears in the file, or -1. */
static long at(const char *path, const char *needle)
{
    char *text = read_or_empty(path);
    const char *s = strstr(text, needle);
    long n = s ? (long)(s - text) : -1;
    free(text);
    return n;
}

static int count(const char *path, const char *needle)
{
    char *text = read_or_empty(path);
    int n = 0;
    for (const char *s = text; (s = strstr(s, needle)); s++)
        n++;
    free(text);
    return n;
}

/* ---- The instance layer's subclass, in the fake app ------------------- */

static void test_the_session_end_is_never_blocked_and_closes_before_it_returns(void)
{
    cli_env *env = cli_env_new();
    env->no_display = false; /* the fake's window needs the real (null) driver */
    char *log = bs_path_join(BS_PATH_WINDOWS, env->root, "app.log");
    char *log_var = bs_xasprintf("FAKE_APP_LOG=%s", log);
    const char *extra[] = {log_var, "FAKE_APP_PUT_BACK_MS=500", NULL};
    cli_proc *app = cli_spawn(env, env_bin("FAKE_APP_BIN"), extra, NULL);
    CHECK(cli_wait_for(log, "listening yes", 15000));

    intptr_t answer = 0;
    CHECK(cli_proc_send(app, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF, SEND_TIMEOUT_MS, &answer));
    CHECK_INT((int)answer, TRUE);
    /* The session end was cancelled (by someone else): nothing happens. */
    CHECK(cli_proc_send(app, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF, SEND_TIMEOUT_MS, NULL));
    CHECK_INT(at(log, "session ending"), -1);

    /* It's ending: everything is done by the time the message returns. */
    CHECK(cli_proc_send(app, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF, SEND_TIMEOUT_MS, NULL));
    long ending = at(log, "session ending"), put = at(log, "put back done"), done = at(log, "session end done");
    CHECK(ending >= 0 && put > ending && done > put);

    /* The mutex went with it: a launch starts fresh at once. */
    const char *zero[] = {log_var, "FAKE_APP_EXIT=0", NULL};
    cli_result r = cli_proc_wait(cli_spawn(env, env_bin("FAKE_APP_BIN"), zero, NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_NOT_CONTAINS(r.err, "already running");
    CHECK_INT(count(log, "started"), 2);
    cli_result_free(&r);

    /* Once is enough; then WM_CLOSE still closes it. */
    CHECK(cli_proc_send(app, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF, SEND_TIMEOUT_MS, NULL));
    CHECK_INT(count(log, "session ending"), 1);
    cli_proc_close(app);
    r = cli_proc_wait(app);
    CHECK_INT(r.exit_code, 3);
    cli_result_free(&r);
    free(log_var);
    free(log);
    cli_env_free(env);
}

/* ---- The real bigscreen ------------------------------------------------ */

/* bigscreen with its window open on Wine's null driver (the Error page:
 * the config has no api_key, so nothing reaches the network), ready once
 * a second launch has raised it (the window is handed to the subclass).
 * The second launch waits for the window to be up, so it can't win the
 * mutex itself. */
static cli_proc *start_bigscreen(cli_env *env)
{
    env->no_display = false;
    cli_env_write_config(env, "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    cli_proc *p = cli_spawn(env, NULL, NULL, NULL);
    CHECK(cli_wait_for(env->log_path, "ui: SDL ", 15000));
    cli_result r = cli_run(env, NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.err, "asked it to come to the front");
    cli_result_free(&r);
    return p;
}

/* Waits until bigscreen (from start_bigscreen) is past its start-up and
 * its loop thread is asleep: the raise the second launch asked for is
 * logged, so is the gamepad subsystem (the last step, started once the
 * loop had nothing to draw, O14), and then the loop thread has used no CPU
 * for a while. On the Error page nothing moves, so it then sleeps in its
 * wait until something happens.
 *
 * crash.exe needs that under Wine (ticket 223). There a thread for another
 * process is made by that process itself: wineserver sends SIGUSR1 to its
 * first thread, bigscreen's loop thread, and the signal handler creates
 * it (pthread_create, which allocates). When the loop thread was inside
 * malloc, drawing a frame through Mesa, the handler waits for the lock its
 * own interrupted code holds, for good: crash.exe gave up at "starting the
 * thread" and bigscreen hung. Asleep in its wait the loop thread holds no
 * lock. The log lines alone aren't enough: the loop thread keeps working
 * for tens of ms after the gamepad line. Windows makes the thread in the
 * kernel; on the PC this only means the crash comes once bigscreen is up
 * and idle, as in W9. */
static void wait_until_idle(cli_env *env, cli_proc *p)
{
    CHECK(cli_wait_for(env->log_path, "ui: a second launch: raising the window", 15000));
    CHECK(cli_wait_for(env->log_path, "gamepad support", 15000)); /* "started in" or "no gamepad support" */
    CHECK(cli_proc_wait_quiet(p, 300, 15000));
}

static void test_bigscreen_saves_and_puts_back_before_the_session_end_returns(void)
{
    cli_env *env = cli_env_new();
    cli_proc *p = start_bigscreen(env);
    intptr_t answer = 0;
    CHECK(cli_proc_send(p, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF, SEND_TIMEOUT_MS, &answer));
    CHECK_INT((int)answer, TRUE);
    CHECK_INT(at(env->log_path, "session is ending"), -1);

    CHECK(cli_proc_send(p, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF, SEND_TIMEOUT_MS, NULL));
    long ending = at(env->log_path, "app: the session is ending (sign-out or shutdown)");
    long stopped = at(env->log_path, "ui: the session is ending: stopping as the window closes");
    long done = at(env->log_path, "app: session end: done");
    CHECK(ending >= 0 && stopped > ending && done > stopped);

    /* Windows ends it once every window has answered; given the time, it
     * closes as if the window had, even with the loop asleep. */
    int code = -1;
    CHECK(cli_os_proc_wait(cli_proc_os(p), 10000, &code));
    CHECK_INT(code, 0);
    cli_result r = cli_proc_wait(p);
    cli_result_free(&r);
    CHECK(at(env->log_path, "window closed") > done);
    cli_env_free(env);
}

/* Alt+F4, End task and taskkill (without /f) send WM_CLOSE: unchanged. */
static void test_bigscreen_closes_on_wm_close(void)
{
    cli_env *env = cli_env_new();
    cli_proc *p = start_bigscreen(env);
    cli_proc_close(p);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 0);
    cli_result_free(&r);
    CHECK(at(env->log_path, "window closed") >= 0);
    CHECK_INT(at(env->log_path, "session is ending"), -1);
    cli_env_free(env);
}

/* crash.exe starts a thread at address 0 in bigscreen: it ends at once
 * with the fault's code, held by no crash dialog (under Wine: no
 * winedbg). A marker it left (as if switched) is deleted by the next
 * start's backstop.
 *
 * Which code depends on Control Flow Guard. bigscreen.exe is built with
 * -mguard=cf (meson/cross/windows-x86_64.ini), so on real Windows ntdll
 * checks a new thread's start address against the CFG table before
 * calling it; address 0 isn't a valid target, so the process is ended by
 * a fast fail, 0xC0000409 (STATUS_STACK_BUFFER_OVERRUN), before the
 * thread runs. Wine doesn't enforce CFG: the call is made and faults,
 * 0xC0000005 (access violation). Either way the process ends at once
 * without running its own code, which is all ADR 0011 needs; any other
 * code is a failure. */
static void test_a_crash_ends_bigscreen_at_once_and_the_next_start_clears_the_marker(void)
{
    cli_env *env = cli_env_new();
    cli_proc *p = start_bigscreen(env);
    /* As if a film had switched the Display: a marker naming the mode to
     * put back, which is the one it has now (Windows puts it back itself
     * when the process ends). */
    cli_result modes = cli_run(env, "display-modes", NULL);
    int w = 0, h = 0;
    double hz = 0;
    const char *now = strstr(modes.out, ", now ");
    CHECK(now && sscanf(now, ", now %dx%d @ %lf Hz", &w, &h, &hz) == 3);
    cli_result_free(&modes);
    char *marker = bs_path_join(cli_path_style(), env->cache_dir, "display-mode");
    char *text =
        bs_xasprintf("version=1\ndisplay=\nwidth=%d\nheight=%d\nrefresh_mhz=%d\n", w, h, (int)(hz * 1000 + 0.5));
    cli_write_file(marker, text, 0600);

    wait_until_idle(env, p);
    char pid[24];
    snprintf(pid, sizeof pid, "%lu", cli_proc_pid(p));
    cli_result crash = cli_proc_wait(cli_spawn(env, env_bin("CRASH_BIN"), NULL, pid, NULL));
    if (crash.exit_code != 0) /* where it stopped (crash.exe prints each step) */
        fprintf(stderr, "crash.exe exited %d:\n%s%s", crash.exit_code, crash.out, crash.err);
    CHECK_INT(crash.exit_code, 0);
    unsigned long said = 0;
    const char *ended = strstr(crash.out, "ended with exit code 0x");
    CHECK(ended && sscanf(ended, "ended with exit code 0x%lx", &said) == 1);
    if (said != 0xC0000005ul && said != 0xC0000409ul)
        fprintf(stderr, "crash.exe says bigscreen ended with 0x%08lX\n", said);
    CHECK(said == 0xC0000005ul || said == 0xC0000409ul); /* a fault, or CFG's fast fail */
    int code = 0;
    if (!cli_os_proc_wait(cli_proc_os(p), 2000, &code)) {
        /* A crash dialog holds it (under Wine, winedbg, which even a
         * TerminateProcess waits for): fail now rather than hang. */
        fprintf(stderr, "bigscreen is still running after the crash: a crash dialog holds it\n");
        cli_proc_terminate(p);
        cli_result_free(&crash);
        CHECK(false);
        cli_env_free(env);
        return; /* p leaks: it can't be reaped */
    }
    cli_result_free(&crash);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, (int)said); /* the code crash.exe saw */
    cli_result_free(&r);
    /* No dialog held it: crash.exe saw the end within its 10 s wait from
     * the thread's start (above), whatever its own start took. */
    CHECK_INT(at(env->log_path, "window closed"), -1);
    char *left = cli_read_file(marker);
    CHECK(left != NULL); /* the crash couldn't delete it */
    free(left);

    /* The next start: the backstop finds the Display already back. */
    p = cli_spawn(env, NULL, NULL, NULL);
    CHECK(cli_wait_for(env->log_path, "marker deleted", 15000));
    for (int i = 0; i < 300 && count(env->log_path, "ui: SDL ") < 2; i++)
        Sleep(50); /* its window, for WM_CLOSE */
    left = cli_read_file(marker);
    CHECK(left == NULL);
    free(left);
    cli_proc_close(p);
    r = cli_proc_wait(p);
    cli_result_free(&r);
    free(text);
    free(marker);
    cli_env_free(env);
}

/* crash.exe <how> makes bigscreen fail an assertion, as one in libmpv or
 * SDL would: it ends, held by no message box (DC-3). crash.exe reports the
 * end only if it comes within its own 10 s wait from the thread's start
 * (a box holds the process for good), so there is no wall-clock bound
 * here: how long crash.exe takes to start under load isn't the product's.
 * Before crash_quietly set the CRT's error mode and SDL's assertion hint, Wine
 * showed "Assertion failed!" / "abnormal program termination" / SDL's
 * assertion box and the process stayed. Returns bigscreen's stderr. */
static char *bigscreen_ends_at_once_on(const char *how)
{
    cli_env *env = cli_env_new();
    cli_proc *p = start_bigscreen(env);
    wait_until_idle(env, p);
    char pid[24];
    snprintf(pid, sizeof pid, "%lu", cli_proc_pid(p));
    cli_result crash = cli_proc_wait(cli_spawn(env, env_bin("CRASH_BIN"), NULL, how, pid, NULL));
    if (crash.exit_code != 0) /* where it stopped (crash.exe prints each step) */
        fprintf(stderr, "crash.exe %s exited %d:\n%s%s", how, crash.exit_code, crash.out, crash.err);
    CHECK_INT(crash.exit_code, 0);
    CHECK_CONTAINS(crash.out, "ended with exit code");
    int code = 0;
    if (!cli_os_proc_wait(cli_proc_os(p), 2000, &code)) {
        fprintf(stderr, "bigscreen is still running after crash.exe %s: a dialog holds it\n", how);
        cli_proc_terminate(p);
        cli_result_free(&crash);
        CHECK(false);
        cli_env_free(env);
        return bs_xstrdup("");
    }
    cli_result_free(&crash);
    cli_result r = cli_proc_wait(p);
    CHECK(r.exit_code != 0);
    CHECK_INT(at(env->log_path, "window closed"), -1);
    char *err = bs_xstrdup(r.err ? r.err : "");
    cli_result_free(&r);
    cli_env_free(env);
    return err;
}

static void test_a_failed_assertion_ends_bigscreen_at_once_with_no_dialog(void)
{
    char *err = bigscreen_ends_at_once_on("--assert");
    CHECK_CONTAINS(err, "Assertion failed"); /* to stderr, not a message box */
    CHECK_CONTAINS(err, "crash.exe --assert");
    free(err);
    free(bigscreen_ends_at_once_on("--abort"));
}

static void test_a_failed_sdl_assertion_ends_bigscreen_at_once_with_no_dialog(void)
{
    free(bigscreen_ends_at_once_on("--sdl-assert"));
}

/* A crash.exe step that stalls (as one can under load) ends crash.exe with
 * exit 3 naming the step, within its own limit, instead of running on until
 * the harness kills it with no reason given. The target is this test
 * process; the stall comes before crash.exe touches it. */
static void test_crash_exe_names_a_step_that_stalls(void)
{
    cli_env *env = cli_env_new();
    char pid[24];
    snprintf(pid, sizeof pid, "%lu", (unsigned long)GetCurrentProcessId());
    const char *extra[] = {"CRASH_STEP_MS=1000", "CRASH_STALL_AT=finding the function", NULL};
    cli_result crash = cli_proc_wait(cli_spawn(env, env_bin("CRASH_BIN"), extra, "--sdl-assert", pid, NULL));
    CHECK_INT(crash.exit_code, 3);
    CHECK_CONTAINS(crash.out, "still at \"finding the function and writing the call\" after 1000 ms");
    CHECK_NOT_CONTAINS(crash.out, "starting the thread");
    cli_result_free(&crash);
    cli_env_free(env);
}

/* First launch (no config, so the template is written and the window
 * opens on the setup message): the log has every line so far, and stdout
 * the setup sentence, while the window is still open. The checklist PC
 * saw an empty log until exit at first launch (W3). */
static void test_first_launch_logs_while_the_window_is_open(void)
{
    cli_env *env = cli_env_new();
    env->no_display = false;
    cli_proc *p = cli_spawn(env, NULL, NULL, NULL);
    CHECK(cli_wait_for(env->log_path, "ui: SDL ", 15000));
    CHECK(at(env->log_path, "error startup: bigscreen needs setting up") >= 0);
    CHECK(at(env->log_path, "info  core: opened in error mode") >= 0);
    CHECK(cli_wait_for(cli_proc_out_path(p), "bigscreen needs setting up", 5000));
    int code = 0;
    CHECK(!cli_os_proc_wait(cli_proc_os(p), 0, &code)); /* the window is still open */
    cli_proc_close(p);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 0);
    cli_result_free(&r);
    cli_env_free(env);
}

int main(void)
{
    RUN(test_the_session_end_is_never_blocked_and_closes_before_it_returns);
    RUN(test_bigscreen_saves_and_puts_back_before_the_session_end_returns);
    RUN(test_bigscreen_closes_on_wm_close);
    RUN(test_first_launch_logs_while_the_window_is_open);
    RUN(test_a_crash_ends_bigscreen_at_once_and_the_next_start_clears_the_marker);
    RUN(test_a_failed_assertion_ends_bigscreen_at_once_with_no_dialog);
    RUN(test_a_failed_sdl_assertion_ends_bigscreen_at_once_with_no_dialog);
    RUN(test_crash_exe_names_a_step_that_stalls);
    return test_report();
}
