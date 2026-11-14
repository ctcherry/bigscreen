/* Single instance on Windows (ticket 12, ADR 0011): the mutex, a second
 * launch's raise through the window message, the wait while nobody
 * answers, no stale lock after TerminateProcess, the closing order, and
 * one instance per data folder. Most tests run the real instance layer in
 * a fake app (fake_instance_app.c, $FAKE_APP_BIN) with a hidden SDL window
 * of bigscreen's class; the rest run the real bigscreen beside it. Under
 * Wine this proves the mechanics; the window really coming to the front
 * is on the hardware checklist.
 *
 * First, the desktop the fake's window lands on is in no job (ticket 35):
 * under Wine the desktop is a process, explorer.exe, and the first window
 * when none is up starts it, inside that process's job. Started by a
 * child in the harness's kill-on-close job, it died with this test, under
 * other tests' windows, and their windows hung for good. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <tlhelp32.h>

#include "../test.h"
#include "cli_harness.h"

static const char *fake_bin(void)
{
    const char *bin = getenv("FAKE_APP_BIN");
    if (!bin) {
        fprintf(stderr, "FAKE_APP_BIN is not set (meson does this)\n");
        exit(99);
    }
    return bin;
}

typedef struct fixture {
    cli_env *env;
    char *app_log; /* the fake app's notes */
    char *log_var; /* FAKE_APP_LOG=... */
} fixture;

static void fixture_init(fixture *f)
{
    f->env = cli_env_new();
    f->env->no_display = false; /* the fake's window needs the real (null) driver */
    f->app_log = bs_path_join(BS_PATH_WINDOWS, f->env->root, "app.log");
    f->log_var = bs_xasprintf("FAKE_APP_LOG=%s", f->app_log);
}

static void fixture_free(fixture *f)
{
    free(f->app_log);
    free(f->log_var);
    cli_env_free(f->env);
}

static char *app_log(const fixture *f)
{
    char *text = cli_read_file(f->app_log);
    return text ? text : bs_xstrdup("");
}

/* How many times the fake app started. */
static int starts(const fixture *f)
{
    char *log = app_log(f);
    int n = 0;
    for (const char *s = log; (s = strstr(s, "started")); s++)
        n++;
    free(log);
    return n;
}

/* Where `needle`'s nth (from 1) appearance starts in the log, or -1. */
static long log_at(const fixture *f, const char *needle, int nth)
{
    char *log = app_log(f);
    const char *s = log;
    for (int i = 0; s && i < nth; i++)
        s = strstr(i ? s + 1 : s, needle);
    long at = s ? (long)(s - log) : -1;
    free(log);
    return at;
}

static bool wait_starts(const fixture *f, int n, int timeout_ms)
{
    for (int waited = 0; starts(f) < n && waited < timeout_ms; waited += 50)
        Sleep(50);
    return starts(f) >= n;
}

/* A first instance with its window open and listening. */
static cli_proc *start_waiting(fixture *f)
{
    const char *extra[] = {f->log_var, NULL};
    cli_proc *p = cli_spawn(f->env, fake_bin(), extra, NULL);
    CHECK(cli_wait_for(f->app_log, "listening yes", 15000));
    return p;
}

static void close_and_wait(cli_proc *p, int want)
{
    cli_proc_close(p);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, want);
    cli_result_free(&r);
}

/* How many explorer.exe processes are in a job (-1: no process list). A
 * process list and IsProcessInJob put this process on no desktop. */
static int explorers_in_a_job(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return -1;
    PROCESSENTRY32W e = {.dwSize = sizeof e};
    int n = 0;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        if (_wcsicmp(e.szExeFile, L"explorer.exe") != 0)
            continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, e.th32ProcessID);
        BOOL in = FALSE;
        if (h && IsProcessInJob(h, NULL, &in) && in) {
            fprintf(stderr, "explorer.exe (pid %lu, started by pid %lu) is in a job\n",
                    (unsigned long)e.th32ProcessID, (unsigned long)e.th32ParentProcessID);
            n++;
        }
        if (h)
            CloseHandle(h);
    }
    CloseHandle(snap);
    return n;
}

static void test_the_desktop_a_window_lands_on_is_in_no_job(void)
{
    fixture f;
    fixture_init(&f);
    cli_proc *first = start_waiting(&f);
    CHECK_INT(explorers_in_a_job(), 0);
    close_and_wait(first, 3);
    fixture_free(&f);
}

static void test_a_second_launch_raises_the_first_and_exits_0(void)
{
    fixture f;
    fixture_init(&f);
    cli_proc *first = start_waiting(&f);

    const char *extra[] = {f.log_var, NULL};
    cli_result second = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(second.exit_code, 0);
    CHECK_CONTAINS(second.err, "bigscreen is already running; asked it to come to the front");
    CHECK_NOT_CONTAINS(second.err, "didn't confirm");
    CHECK(cli_wait_for(f.app_log, "raise token=\n", 5000)); /* Windows carries no token */
    cli_result_free(&second);

    second = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(second.exit_code, 0);
    cli_result_free(&second);
    for (int i = 0; i < 100 && log_at(&f, "raise token=", 2) < 0; i++)
        Sleep(50);
    CHECK(log_at(&f, "raise token=", 2) >= 0);

    CHECK_INT(starts(&f), 1); /* only the first app ever started */
    close_and_wait(first, 3);
    fixture_free(&f);
}

/* The mutex held but no window yet (the app is starting): a launch waits
 * for the window, then raises it. */
static void test_a_launch_during_startup_waits_for_the_window_then_raises(void)
{
    fixture f;
    fixture_init(&f);
    const char *slow[] = {f.log_var, "FAKE_APP_WINDOW_DELAY_MS=1500", NULL};
    cli_proc *first = cli_spawn(f.env, fake_bin(), slow, NULL);
    CHECK(cli_wait_for(f.app_log, "started", 10000));
    const char *extra[] = {f.log_var, NULL};
    cli_result second = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(second.exit_code, 0);
    CHECK_CONTAINS(second.err, "asked it to come to the front");
    CHECK(cli_wait_for(f.app_log, "raise token=", 5000));
    CHECK_INT(starts(&f), 1);
    cli_result_free(&second);
    close_and_wait(first, 3);
    fixture_free(&f);
}

/* The mutex held and nobody answering, then let go: a launch waits for it
 * and starts. */
static void test_a_launch_while_the_mutex_is_held_waits_then_starts(void)
{
    fixture f;
    fixture_init(&f);
    const char *hold[] = {f.log_var, "FAKE_APP_EXIT=4", "FAKE_APP_HOLD_MS=1500", NULL};
    cli_proc *first = cli_spawn(f.env, fake_bin(), hold, NULL);
    CHECK(cli_wait_for(f.app_log, "started", 10000));
    const char *five[] = {f.log_var, "FAKE_APP_EXIT=5", NULL};
    cli_proc *second = cli_spawn(f.env, fake_bin(), five, NULL);
    Sleep(500);
    CHECK_INT(starts(&f), 1); /* still waiting */
    cli_result r = cli_proc_wait(second);
    CHECK_INT(r.exit_code, 5); /* it started, and exited as itself */
    CHECK_NOT_CONTAINS(r.err, "already running");
    cli_result_free(&r);
    CHECK_INT(starts(&f), 2);
    long exiting = log_at(&f, "exiting", 1), started = log_at(&f, "started", 2);
    CHECK(exiting >= 0 && started > exiting); /* not before the first let go */
    r = cli_proc_wait(first);
    CHECK_INT(r.exit_code, 4);
    cli_result_free(&r);
    fixture_free(&f);
}

/* TerminateProcess ends the app with no closing: Windows closes the mutex
 * handle, so the next launch starts at once, with nothing left to wait
 * for. */
static void test_no_stale_lock_after_terminate(void)
{
    fixture f;
    fixture_init(&f);
    cli_proc *first = start_waiting(&f);
    cli_proc_terminate(first);
    cli_result r = cli_proc_wait(first);
    cli_result_free(&r);

    ULONGLONG t0 = GetTickCount64();
    const char *zero[] = {f.log_var, "FAKE_APP_EXIT=0", NULL};
    r = cli_proc_wait(cli_spawn(f.env, fake_bin(), zero, NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_NOT_CONTAINS(r.err, "already running");
    CHECK(GetTickCount64() - t0 < 6000); /* far under the 12 s wait */
    CHECK_INT(starts(&f), 2);
    cli_result_free(&r);
    fixture_free(&f);
}

/* ADR 0006's ticket-28 amendment, on Windows: the window goes, then the
 * Display is put back with the mutex still held (a launch then waits),
 * then the mutex goes, before a slow teardown ends. A launch then starts
 * fresh while the old process is still there, and the next one raises
 * the fresh one. */
static void test_the_closing_order_lets_a_new_launch_start_while_the_old_one_hangs(void)
{
    fixture f;
    fixture_init(&f);
    const char *slow[] = {f.log_var, "FAKE_APP_PUT_BACK_MS=1500", "FAKE_APP_CLOSE_THEN_SLEEP=4000", NULL};
    cli_proc *old = cli_spawn(f.env, fake_bin(), slow, NULL);
    CHECK(cli_wait_for(f.app_log, "listening yes", 15000));
    cli_proc_close(old);
    CHECK(cli_wait_for(f.app_log, "putting back", 5000));

    const char *extra[] = {f.log_var, NULL};
    cli_proc *fresh = cli_spawn(f.env, fake_bin(), extra, NULL);
    CHECK(wait_starts(&f, 2, 10000));
    long put_back = log_at(&f, "put back done", 1), started = log_at(&f, "started", 2);
    CHECK(put_back >= 0 && started > put_back); /* held through the put-back */
    CHECK(log_at(&f, "exiting", 1) < 0);         /* while the old one hangs */
    CHECK_INT(log_at(&f, "raise token=", 1), -1); /* a start, not a raise */
    for (int i = 0; i < 200 && log_at(&f, "listening yes", 2) < 0; i++)
        Sleep(50);
    CHECK(log_at(&f, "listening yes", 2) >= 0); /* the fresh one's window */

    cli_result again = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(again.exit_code, 0); /* raises the fresh one */
    cli_result_free(&again);
    CHECK(cli_wait_for(f.app_log, "raise token=", 5000));

    cli_result r = cli_proc_wait(old);
    CHECK_INT(r.exit_code, 7);
    cli_result_free(&r);
    close_and_wait(fresh, 3);
    fixture_free(&f);
}

/* LOCALAPPDATA in capitals, with backslashes, a ".." and a trailing
 * separator: the same folder. */
static char *respelled(const char *folder)
{
    char *s = bs_xasprintf("%s/../Local/", folder);
    for (char *c = s; *c; c++)
        *c = *c == '/' ? '\\' : (char)toupper((unsigned char)*c);
    return s;
}

/* One bigscreen per data folder (ADR 0011's amendment). */
static void test_one_instance_per_data_folder(void)
{
    fixture a, b;
    fixture_init(&a);
    fixture_init(&b);
    cli_proc *pa = start_waiting(&a);
    cli_proc *pb = start_waiting(&b); /* another folder: side by side */
    CHECK_INT(starts(&a), 1);
    CHECK_INT(starts(&b), 1);

    char *var = respelled(a.env->localappdata);
    char *local = bs_xasprintf("LOCALAPPDATA=%s", var);
    const char *extra[] = {a.log_var, local, NULL};
    cli_result r = cli_proc_wait(cli_spawn(a.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.err, "asked it to come to the front");
    CHECK(cli_wait_for(a.app_log, "raise token=", 5000));
    cli_result_free(&r);
    char *log = app_log(&b);
    CHECK_NOT_CONTAINS(log, "raise"); /* only a's */
    free(log);
    free(local);
    free(var);

    close_and_wait(pa, 3);
    close_and_wait(pb, 3);
    fixture_free(&a);
    fixture_free(&b);
}

/* ---- The real bigscreen ---------------------------------------------- */

/* The CLI commands never take the mutex or hand off, even while an
 * instance runs. */
static void test_cli_commands_ignore_a_running_instance(void)
{
    fixture f;
    fixture_init(&f);
    cli_env_write_config(f.env, "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    cli_proc *first = start_waiting(&f);
    const char *commands[] = {"--check", "paths", "display-modes", "--help", "--sync-once"};
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        cli_result r = cli_run(f.env, commands[i], NULL);
        CHECK_NOT_CONTAINS(r.err, "already running");
        CHECK_NOT_CONTAINS(r.err, "supervisor");
        cli_result_free(&r);
    }
    cli_result r = cli_run(f.env, "--check", NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "sonarr.api_key is missing.");
    cli_result_free(&r);
    char *log = app_log(&f);
    CHECK_NOT_CONTAINS(log, "raise");
    free(log);
    close_and_wait(first, 3);
    fixture_free(&f);
}

static void test_bigscreen_launched_twice_raises_the_running_one(void)
{
    fixture f;
    fixture_init(&f);
    cli_proc *first = start_waiting(&f);
    cli_result r = cli_run(f.env, NULL);
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.err, "bigscreen is already running; asked it to come to the front");
    CHECK_NOT_CONTAINS(r.out, "couldn't open its window"); /* the app never started */
    cli_result_free(&r);
    r = cli_run(f.env, "--config", f.env->config_path, NULL); /* --config is still a launch */
    CHECK_INT(r.exit_code, 0);
    cli_result_free(&r);
    CHECK(cli_wait_for(f.app_log, "raise token=", 5000));
    close_and_wait(first, 3);
    fixture_free(&f);
}

/* bigscreen itself as the instance: it holds the mutex while it runs and
 * lets go by the time it exits (its window fails on SDL's dummy driver). */
static void test_bigscreen_lets_go_of_the_mutex_when_it_exits(void)
{
    fixture f;
    fixture_init(&f);
    f.env->no_display = true;
    cli_env_write_config(f.env, "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    cli_result r = cli_run(f.env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "couldn't open its window");
    CHECK_NOT_CONTAINS(r.err, "single-instance");
    cli_result_free(&r);
    const char *zero[] = {f.log_var, "FAKE_APP_EXIT=0", NULL};
    r = cli_proc_wait(cli_spawn(f.env, fake_bin(), zero, NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_INT(starts(&f), 1);
    cli_result_free(&r);
    fixture_free(&f);
}

int main(void)
{
    RUN(test_the_desktop_a_window_lands_on_is_in_no_job);
    RUN(test_a_second_launch_raises_the_first_and_exits_0);
    RUN(test_a_launch_during_startup_waits_for_the_window_then_raises);
    RUN(test_a_launch_while_the_mutex_is_held_waits_then_starts);
    RUN(test_no_stale_lock_after_terminate);
    RUN(test_the_closing_order_lets_a_new_launch_start_while_the_old_one_hangs);
    RUN(test_one_instance_per_data_folder);
    RUN(test_cli_commands_ignore_a_running_instance);
    RUN(test_bigscreen_launched_twice_raises_the_running_one);
    RUN(test_bigscreen_lets_go_of_the_mutex_when_it_exits);
    return test_report();
}
