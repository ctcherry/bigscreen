/* The Supervisor (ticket 11): the single-instance lock, a second launch's
 * hand-off, signal forwarding, the child's exit status and the leftover
 * marker. Most tests run the real Supervisor around a fake app
 * (fake_supervised_app.c, $FAKE_APP_BIN); the rest run the real bigscreen
 * beside it. $XDG_RUNTIME_DIR is the env's own folder; most tests have no
 * Wayland socket in it. The tests of the Supervisor's real restore (after
 * test_the_waiting_app_ends_when_its_test_is_gone) start a fake compositor
 * there (tests/platform/fake_compositor.h, a thread in this test) and give
 * the children WAYLAND_DISPLAY=wayland-fake; nothing reaches the real
 * compositor. Without wayland-server they are skipped. */
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../test.h"
#include "cli_harness_os.h"
#include "cli_harness_posix.h"
#ifdef BS_HAVE_FAKE_COMPOSITOR
#include "fake_compositor.h"
#endif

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
    char *app_log;      /* the fake app's notes */
    char *log_var;      /* FAKE_APP_LOG=... */
    char *marker;       /* <cache>/bigscreen/display-mode */
} fixture;

static void fixture_init(fixture *f)
{
    f->env = cli_env_new();
    f->app_log = bs_path_join(BS_PATH_POSIX, f->env->root, "app.log");
    f->log_var = bs_xasprintf("FAKE_APP_LOG=%s", f->app_log);
    f->marker = bs_path_join(BS_PATH_POSIX, f->env->cache_home, "bigscreen/display-mode");
}

static void fixture_free(fixture *f)
{
    free(f->app_log);
    free(f->log_var);
    free(f->marker);
    cli_env_free(f->env);
}

/* A first instance that waits for raises and signals. */
static cli_proc *start_waiting(fixture *f)
{
    const char *extra[] = {f->log_var, NULL};
    cli_proc *p = cli_spawn(f->env, fake_bin(), extra, NULL);
    CHECK(cli_wait_for(f->app_log, "listening yes", 5000));
    return p;
}

static char *app_log(const fixture *f)
{
    char *text = cli_read_file(f->app_log);
    return text ? text : bs_xstrdup("");
}

/* The app's pid from its "started pid=" note, or 0 (a failed check) when
 * there is none: a changed note must never become kill(0, ...), which
 * signals the test's whole process group. */
static pid_t started_pid(const fixture *f)
{
    char *log = app_log(f);
    const char *s = strstr(log, "started pid=");
    long pid = s ? strtol(s + 12, NULL, 10) : 0;
    free(log);
    CHECK(pid > 1);
    return pid > 1 ? (pid_t)pid : 0;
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

static void test_a_second_launch_raises_the_first_and_exits_0(void)
{
    fixture f;
    fixture_init(&f);
    cli_proc *first = start_waiting(&f);

    const char *extra[] = {f.log_var, "XDG_ACTIVATION_TOKEN=kwin-token-123", NULL};
    cli_result second = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(second.exit_code, 0);
    CHECK_CONTAINS(second.err, "bigscreen is already running; asked it to come to the front");
    CHECK(cli_wait_for(f.app_log, "raise token=kwin-token-123", 5000));
    cli_result_free(&second);

    /* Without a token, a bare raise. */
    const char *bare[] = {f.log_var, NULL};
    second = cli_proc_wait(cli_spawn(f.env, fake_bin(), bare, NULL));
    CHECK_INT(second.exit_code, 0);
    CHECK(cli_wait_for(f.app_log, "raise token=\n", 5000));
    cli_result_free(&second);

    CHECK_INT(starts(&f), 1); /* only the first app ever started */

    cli_proc_signal(first, SIGTERM);
    cli_result r = cli_proc_wait(first);
    CHECK_INT(r.exit_code, 3); /* the fake app's status, passed on */
    cli_result_free(&r);
    fixture_free(&f);
}

static void test_sigterm_and_sigint_are_forwarded_and_the_child_waited_for(void)
{
    int sigs[] = {SIGTERM, SIGINT};
    for (size_t i = 0; i < 2; i++) {
        fixture f;
        fixture_init(&f);
        cli_proc *p = start_waiting(&f);
        cli_proc_signal(p, sigs[i]);
        cli_result r = cli_proc_wait(p);
        CHECK_INT(r.exit_code, 3);
        char *log = app_log(&f);
        char *want = bs_xasprintf("term %d", sigs[i]);
        CHECK_CONTAINS(log, want); /* the child got it, and exited before the parent */
        free(want);
        free(log);
        cli_result_free(&r);
        fixture_free(&f);
    }
}

static void test_the_parent_exits_with_the_childs_status(void)
{
    fixture f;
    fixture_init(&f);
    const char *five[] = {f.log_var, "FAKE_APP_EXIT=5", NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), five, NULL));
    CHECK_INT(r.exit_code, 5);
    CHECK_NOT_CONTAINS(r.err, "after the app exited"); /* no marker: nothing to do */
    cli_result_free(&r);

    const char *killed[] = {f.log_var, "FAKE_APP_EXIT=kill", NULL};
    r = cli_proc_wait(cli_spawn(f.env, fake_bin(), killed, NULL));
    CHECK_INT(r.exit_code, 128 + SIGKILL);
    CHECK_CONTAINS(r.err, "the app was killed by signal 9");
    cli_result_free(&r);

    CHECK_INT(starts(&f), 2); /* it never restarts the app: one start per launch */
    fixture_free(&f);
}

/* A marker left after the child is gone: with no compositor it can't be
 * put back, so it stays for the next start (the app's backstop). */
static void test_a_leftover_marker_with_no_compositor_stays_for_the_next_start(void)
{
    fixture f;
    fixture_init(&f);
    const char *extra[] = {f.log_var, "FAKE_APP_MARKER=23976", "FAKE_APP_EXIT=kill", NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 128 + SIGKILL);
    CHECK_CONTAINS(r.err, "supervisor: after the app exited: the display-mode marker names HDMI-A-2, which isn't "
                          "connected; it stays for later");
    CHECK(access(f.marker, F_OK) == 0);
    /* The line also reaches the log, if its folder is there (the app makes it). */
    cli_result_free(&r);

    free(cli_env_mkdir(f.env, "home/.local/state/bigscreen"));
    const char *again[] = {f.log_var, "FAKE_APP_EXIT=0", NULL};
    r = cli_proc_wait(cli_spawn(f.env, fake_bin(), again, NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK(access(f.marker, F_OK) == 0);
    char *log = cli_read_file(f.env->log_path);
    CHECK_CONTAINS(log ? log : "", "warn  supervisor: after the app exited: the display-mode marker names HDMI-A-2");
    free(log);
    cli_result_free(&r);
    fixture_free(&f);
}

static void test_an_unreadable_marker_is_deleted(void)
{
    fixture f;
    fixture_init(&f);
    const char *extra[] = {f.log_var, "FAKE_APP_MARKER=junk", "FAKE_APP_EXIT=1", NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.err, "is unreadable");
    CHECK(access(f.marker, F_OK) != 0);
    cli_result_free(&r);
    fixture_free(&f);
}

/* A killed run leaves its socket (and lock file) behind; the next start
 * takes over. */
static void test_a_stale_socket_does_not_stop_a_new_start(void)
{
    fixture f;
    fixture_init(&f);
    char *sock = cli_env_write(f.env, "run/bigscreen.sock", "stale", 0600);
    char *lock = cli_env_write(f.env, "run/bigscreen.lock", "", 0600);
    cli_proc *first = start_waiting(&f);
    const char *extra[] = {f.log_var, NULL};
    cli_result second = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(second.exit_code, 0);
    CHECK(cli_wait_for(f.app_log, "raise token=", 5000));
    cli_result_free(&second);
    cli_proc_signal(first, SIGTERM);
    cli_result r = cli_proc_wait(first);
    CHECK_INT(r.exit_code, 3);
    CHECK(access(sock, F_OK) != 0); /* removed on the way out */
    cli_result_free(&r);
    free(sock);
    free(lock);
    fixture_free(&f);
}

/* The lock held but nobody answering: the app is closing (its restore can
 * take seconds). A launch waits for the lock, then starts. */
static void test_a_launch_while_the_app_is_closing_waits_then_starts(void)
{
    fixture f;
    fixture_init(&f);
    char *lock = cli_env_write(f.env, "run/bigscreen.lock", "", 0600);
    int fd = open(lock, O_RDWR | O_CLOEXEC);
    CHECK(fd >= 0 && flock(fd, LOCK_EX) == 0);
    const char *extra[] = {f.log_var, "FAKE_APP_EXIT=4", NULL};
    cli_proc *p = cli_spawn(f.env, fake_bin(), extra, NULL);
    /* Running (not still starting up on a loaded box), then given time to
     * start if it didn't wait. */
    CHECK(cli_wait_for(f.app_log, "acquiring", 5000));
    usleep(300 * 1000);
    char *log = app_log(&f);
    CHECK_NOT_CONTAINS(log, "started");
    free(log);
    close(fd);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 4);
    log = app_log(&f);
    CHECK_CONTAINS(log, "started");
    free(log);
    cli_result_free(&r);
    free(lock);
    fixture_free(&f);
}

/* The child holds the lock and the socket too, so a SIGKILLed parent still
 * leaves one raisable instance. */
static void test_with_the_parent_killed_the_app_still_answers(void)
{
    fixture f;
    fixture_init(&f);
    cli_proc *first = start_waiting(&f);
    pid_t child = started_pid(&f);
    cli_proc_signal(first, SIGKILL);
    cli_result r = cli_proc_wait(first);
    cli_result_free(&r);

    const char *extra[] = {f.log_var, NULL};
    cli_result second = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(second.exit_code, 0);
    CHECK(cli_wait_for(f.app_log, "raise token=", 5000));
    cli_result_free(&second);
    if (child > 1) {
        kill(child, SIGTERM);
        CHECK(cli_wait_for(f.app_log, "term", 5000));
    }
    fixture_free(&f);
}

/* Ticket 28: an app that says "closing" and then hangs in its exit. The
 * lock and socket are free at once, a second launch starts a fresh
 * instance (not a raise to the dying one), and the old Supervisor, when
 * the old app finally exits, passes on its status without touching the
 * new instance's socket. */
static void test_a_closing_app_lets_a_new_launch_start_while_it_hangs(void)
{
    fixture f;
    fixture_init(&f);
    char *sock = bs_path_join(BS_PATH_POSIX, f.env->root, "run/bigscreen.sock");
    char *lock = bs_path_join(BS_PATH_POSIX, f.env->root, "run/bigscreen.lock");
    const char *slow[] = {f.log_var, "FAKE_APP_CLOSE_THEN_SLEEP=3000", NULL};
    cli_proc *old = cli_spawn(f.env, fake_bin(), slow, NULL);
    CHECK(cli_wait_for(f.app_log, "closing sent", 5000));

    /* The lock frees and the socket goes, with the old process still alive. */
    bool free_lock = false;
    for (int i = 0; i < 100 && !free_lock; i++) {
        int fd = open(lock, O_RDWR | O_CLOEXEC);
        free_lock = fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0;
        if (fd >= 0)
            close(fd);
        if (!free_lock)
            usleep(50 * 1000);
    }
    CHECK(free_lock);
    CHECK(access(sock, F_OK) != 0);

    const char *extra[] = {f.log_var, NULL};
    cli_proc *fresh = cli_spawn(f.env, fake_bin(), extra, NULL);
    for (int i = 0; i < 100 && (starts(&f) < 2 || access(sock, F_OK) != 0); i++)
        usleep(50 * 1000);
    CHECK_INT(starts(&f), 2); /* a fresh instance, not a raise to the dying one */
    CHECK(access(sock, F_OK) == 0);

    cli_result r = cli_proc_wait(old); /* exits 7 after its sleep */
    CHECK_INT(r.exit_code, 7);
    cli_result_free(&r);
    CHECK(access(sock, F_OK) == 0); /* the new instance's, untouched */

    cli_result again = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(again.exit_code, 0); /* raises the fresh one */
    cli_result_free(&again);
    CHECK(cli_wait_for(f.app_log, "raise token=", 5000));
    cli_proc_signal(fresh, SIGTERM);
    r = cli_proc_wait(fresh);
    CHECK_INT(r.exit_code, 3);
    cli_result_free(&r);
    free(sock);
    free(lock);
    fixture_free(&f);
}

/* SIGHUP (the terminal or session going away) reaches the app as SIGTERM:
 * the app has no SIGHUP handler, and SIGTERM gets it the closing save. */
static void test_sighup_is_forwarded_as_sigterm(void)
{
    fixture f;
    fixture_init(&f);
    cli_proc *p = start_waiting(&f);
    cli_proc_signal(p, SIGHUP);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 3);
    char *log = app_log(&f);
    char *want = bs_xasprintf("term %d", SIGTERM);
    CHECK_CONTAINS(log, want);
    free(want);
    free(log);
    CHECK_NOT_CONTAINS(r.err, "killed by signal");
    cli_result_free(&r);
    fixture_free(&f);
}

/* PL-2: a second launch that gave up (it waits 2 s) before a slow start's
 * listener ran. Its request waits on the socket; the listener answers a
 * closed connection, which must fail with EPIPE, not end the app with
 * SIGPIPE. The fake app leaves SIGPIPE at its default (bigscreen's main
 * ignores it), so this sees the listener's own send. */
static void test_a_raise_whose_sender_has_gone_does_not_kill_the_app(void)
{
    fixture f;
    fixture_init(&f);
    char *sock = bs_path_join(BS_PATH_POSIX, f.env->root, "run/bigscreen.sock");
    const char *extra[] = {f.log_var, "FAKE_APP_LISTEN_DELAY_MS=1000", NULL};
    cli_proc *p = cli_spawn(f.env, fake_bin(), extra, NULL);
    CHECK(cli_wait_for(f.app_log, "started", 5000));
    char *log = app_log(&f);
    CHECK_NOT_CONTAINS(log, "listening"); /* still starting */
    free(log);

    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", sock);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0);
    CHECK(write(fd, "raise\n", 6) == 6);
    close(fd); /* gone before the answer */

    CHECK(cli_wait_for(f.app_log, "raise token=", 5000));
    usleep(200 * 1000); /* past the answer */
    cli_proc_signal(p, SIGTERM);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 3); /* still alive to take SIGTERM */
    CHECK_NOT_CONTAINS(r.err, "killed by signal");
    log = app_log(&f);
    CHECK_CONTAINS(log, "term 15");
    free(log);
    cli_result_free(&r);
    free(sock);
    fixture_free(&f);
}

static void own_process_group(void) { setpgid(0, 0); }

/* UL-10: closing a terminal sends SIGHUP to its whole process group, so
 * the app gets it straight from the kernel as well as from the Supervisor
 * (as SIGTERM). The app ignores SIGHUP and goes out through SIGTERM: its
 * closing order runs, and the Supervisor exits with the app's status. */
static void test_sighup_to_the_process_group_ends_the_app_through_closing(void)
{
    fixture f;
    fixture_init(&f);
    const char *extra[] = {f.log_var, "FAKE_APP_CLOSE_ON_TERM=1", NULL};
    cli_set_child_setup(own_process_group);
    cli_proc *p = cli_spawn(f.env, fake_bin(), extra, NULL);
    cli_set_child_setup(NULL);
    CHECK(cli_wait_for(f.app_log, "listening yes", 5000));
    CHECK(kill(-cli_proc_pid(p), SIGHUP) == 0);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 3);
    CHECK_NOT_CONTAINS(r.err, "killed by signal");
    char *log = app_log(&f);
    char *want = bs_xasprintf("term %d", SIGTERM);
    CHECK_CONTAINS(log, want);
    CHECK_CONTAINS(log, "closing on term");
    free(want);
    free(log);
    cli_result_free(&r);
    fixture_free(&f);
}

/* For cli_set_child_setup: what a launcher can leave behind. */
static void stderr_to_a_dead_pipe(void)
{
    int fds[2];
    if (pipe(fds) == 0) { /* the reader has gone: `| tee` killed, ssh dropped */
        close(fds[0]);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
    }
}

static void sigchld_ignored(void) { signal(SIGCHLD, SIG_IGN); } /* survives exec */

/* DC-2: with stderr on a pipe nobody reads, the Supervisor puts the display
 * back before it writes anything about the app's death. The fake app, unlike
 * bigscreen's main, leaves SIGPIPE at its default, so the Supervisor still
 * dies on its first line; the restore (here, deleting an unreadable marker)
 * has happened by then. */
static void test_the_supervisor_restores_before_it_writes_to_a_dead_stderr(void)
{
    fixture f;
    fixture_init(&f);
    const char *extra[] = {f.log_var, "FAKE_APP_MARKER=junk", "FAKE_APP_EXIT=kill", NULL};
    cli_set_child_setup(stderr_to_a_dead_pipe);
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    cli_set_child_setup(NULL);
    CHECK(cli_wait_for(f.app_log, "started", 5000));
    CHECK(access(f.marker, F_OK) != 0);
    cli_result_free(&r);
    fixture_free(&f);
}

/* DC-10: a launcher that leaves SIGCHLD ignored would have the kernel reap
 * the app, and the Supervisor would report exit 0 for a crash. */
static void test_the_childs_status_survives_sigchld_ignored_at_exec(void)
{
    fixture f;
    fixture_init(&f);
    cli_set_child_setup(sigchld_ignored);
    const char *five[] = {f.log_var, "FAKE_APP_EXIT=5", NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), five, NULL));
    CHECK_INT(r.exit_code, 5);
    cli_result_free(&r);
    const char *killed[] = {f.log_var, "FAKE_APP_EXIT=kill", NULL};
    r = cli_proc_wait(cli_spawn(f.env, fake_bin(), killed, NULL));
    CHECK_INT(r.exit_code, 128 + SIGKILL);
    CHECK_CONTAINS(r.err, "the app was killed by signal 9");
    cli_result_free(&r);
    cli_set_child_setup(NULL);
    fixture_free(&f);
}

static void test_without_a_runtime_dir_it_runs_unlocked(void)
{
    fixture f;
    fixture_init(&f);
    const char *extra[] = {f.log_var, "XDG_RUNTIME_DIR=-", "FAKE_APP_EXIT=0", NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 0);
    CHECK_CONTAINS(r.err, "XDG_RUNTIME_DIR isn't set; running without the single-instance lock");
    char *log = app_log(&f);
    CHECK_CONTAINS(log, "started");
    free(log);
    cli_result_free(&r);
    fixture_free(&f);
}

/* ---- The real bigscreen ---------------------------------------------- */

/* The CLI commands never take the lock or hand off, even while an
 * instance runs. */
static void test_cli_commands_ignore_a_running_instance(void)
{
    fixture f;
    fixture_init(&f);
    cli_env_write_config(f.env, "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    cli_proc *first = start_waiting(&f);
    const char *commands[][2] = {{"--check", NULL}, {"paths", NULL}, {"display-modes", NULL}, {"--help", NULL},
                                 {"--sync-once", NULL}};
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        cli_result r = cli_run(f.env, commands[i][0], NULL);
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
    cli_proc_signal(first, SIGTERM);
    r = cli_proc_wait(first);
    cli_result_free(&r);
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
    cli_proc_signal(first, SIGTERM);
    r = cli_proc_wait(first);
    cli_result_free(&r);
    fixture_free(&f);
}

/* No display: the app fails to open its window (exit 1) and the marker a
 * killed run left stays, both after the app's own startup restore and the
 * Supervisor's, for the next start. */
static void test_bigscreen_keeps_its_status_and_the_marker_with_no_compositor(void)
{
    fixture f;
    fixture_init(&f);
    cli_env_write_config(f.env, "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    char *marker = cli_env_write(f.env, "home/.cache/bigscreen/display-mode",
                                 "version=1\noutput=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n", 0600);
    cli_result r = cli_run(f.env, NULL);
    CHECK_INT(r.exit_code, 1);
    CHECK_CONTAINS(r.out, "bigscreen couldn't open its window");
    CHECK_CONTAINS(r.err, "supervisor: after the app exited: the display-mode marker names HDMI-A-2");
    CHECK(access(marker, F_OK) == 0);
    char *log = cli_read_file(f.env->log_path);
    CHECK_CONTAINS(log ? log : "", "supervisor: after the app exited");
    free(log);
    cli_result_free(&r);
    free(marker);
    fixture_free(&f);
}

/* XC-8: with stderr on a pipe nobody reads, bigscreen (SIGPIPE ignored from
 * main, so in both processes) neither dies on its first log line nor
 * stops the Supervisor's restore: the app's own status, and the restore's
 * line in the log. */
static void test_bigscreen_with_a_dead_stderr_keeps_its_status_and_restores(void)
{
    fixture f;
    fixture_init(&f);
    cli_env_write_config(f.env, "[sonarr]\nurl = \"http://sonarr.test:8989\"\n", 0600);
    char *marker = cli_env_write(f.env, "home/.cache/bigscreen/display-mode",
                                 "version=1\noutput=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n", 0600);
    cli_set_child_setup(stderr_to_a_dead_pipe);
    cli_result r = cli_proc_wait(cli_spawn(f.env, NULL, NULL, NULL));
    cli_set_child_setup(NULL);
    CHECK_INT(r.exit_code, 1); /* no window, as with a live stderr */
    char *log = cli_read_file(f.env->log_path);
    CHECK_CONTAINS(log ? log : "", "supervisor: after the app exited");
    CHECK_NOT_CONTAINS(log ? log : "", "killed by signal");
    free(log);
    cli_result_free(&r);
    free(marker);
    fixture_free(&f);
}

/* The fake app ends itself when the test that started it is gone (a test
 * that timed out or crashed must not leave it running for ever). Here its
 * owner is a stand-in process that the test kills. */
static void test_the_waiting_app_ends_when_its_test_is_gone(void)
{
    fixture f;
    fixture_init(&f);
    pid_t stand_in = fork();
    if (stand_in == 0) {
        pause();
        _exit(0);
    }
    CHECK(stand_in > 1);
    char *owner = bs_xasprintf("FAKE_APP_OWNER=%d", (int)stand_in);
    const char *extra[] = {f.log_var, owner, NULL};
    cli_proc *p = cli_spawn(f.env, fake_bin(), extra, NULL);
    CHECK(cli_wait_for(f.app_log, "listening yes", 5000));
    if (stand_in > 1) {
        kill(stand_in, SIGKILL);
        waitpid(stand_in, NULL, 0);
    }
    CHECK(cli_wait_for(f.app_log, "owner gone", 5000));
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 3);
    cli_result_free(&r);
    free(owner);
    fixture_free(&f);
}

#ifdef BS_HAVE_FAKE_COMPOSITOR
/* ---- The Supervisor's real restore, against a fake compositor ------------------ */

/* A fake compositor in the env's own runtime folder, with one output
 * (`output`; the fake app's marker names HDMI-A-2) at 3840x2160 and 60,
 * 59.94, 24 and 23.976 Hz, at modes[current]. Children reach it with
 * WAYLAND_DISPLAY=wayland-fake (the harness gives them the env's
 * XDG_RUNTIME_DIR). */
static fc *start_compositor(const fixture *f, const char *output, int current)
{
    static const fc_mode tv[] = {
        {3840, 2160, 60000, true, false},
        {3840, 2160, 59940, false, false},
        {3840, 2160, 24000, false, false},
        {3840, 2160, 23976, false, false},
    };
    char *sock = bs_path_join(BS_PATH_POSIX, f->env->runtime_dir, "wayland-fake");
    fc *c = fc_start(sock, &(fc_options){.shape = FC_KDE_REGISTRY});
    fc_output_add(c, output, "Sony", "TV", 1, tv, 4, current);
    free(sock);
    return c;
}

static void test_a_killed_app_has_its_display_put_back(void)
{
    fixture f;
    fixture_init(&f);
    fc *c = start_compositor(&f, "HDMI-A-2", 3); /* the app left it at 23.976 */
    const char *extra[] = {f.log_var, "WAYLAND_DISPLAY=wayland-fake", "FAKE_APP_MARKER=60000", "FAKE_APP_EXIT=kill",
                           NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 128 + SIGKILL);
    const char *restored = "supervisor: after the app exited: put HDMI-A-2 back to 3840x2160@60.000 Hz; marker deleted";
    CHECK_CONTAINS(r.err, restored);
    CHECK_CONTAINS(r.err, "the app was killed by signal 9");
    const char *at = strstr(r.err, restored), *killed = strstr(r.err, "the app was killed by signal 9");
    CHECK(at && killed && at < killed); /* put back before anything about the death */
    CHECK(access(f.marker, F_OK) != 0);
    CHECK_INT(fc_counts_now(c).applies, 1);
    fc_apply a = fc_apply_at(c, 0);
    CHECK_STR(a.output, "HDMI-A-2");
    CHECK_INT(a.width, 3840);
    CHECK_INT(a.height, 2160);
    CHECK_INT(a.refresh_mhz, 60000);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
    cli_result_free(&r);
    fc_stop(c);
    fixture_free(&f);
}

static void test_a_display_already_back_only_loses_its_marker(void)
{
    fixture f;
    fixture_init(&f);
    fc *c = start_compositor(&f, "HDMI-A-2", 0);
    const char *extra[] = {f.log_var, "WAYLAND_DISPLAY=wayland-fake", "FAKE_APP_MARKER=60000", "FAKE_APP_EXIT=kill",
                           NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 128 + SIGKILL);
    CHECK_CONTAINS(r.err, "supervisor: after the app exited: HDMI-A-2 is already at 3840x2160@60.000 Hz; marker deleted");
    CHECK(access(f.marker, F_OK) != 0);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 0);
    cli_result_free(&r);
    fc_stop(c);
    fixture_free(&f);
}

static void test_a_refused_restore_keeps_the_marker(void)
{
    fixture f;
    fixture_init(&f);
    fc *c = start_compositor(&f, "HDMI-A-2", 3);
    fc_on_apply(c, FC_FAILED, "the TV said no");
    const char *extra[] = {f.log_var, "WAYLAND_DISPLAY=wayland-fake", "FAKE_APP_MARKER=60000", "FAKE_APP_EXIT=5",
                           NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 5); /* still the app's */
    CHECK_CONTAINS(r.err, "supervisor: after the app exited: putting HDMI-A-2 back to 3840x2160@60.000 Hz failed: "
                          "the TV said no; the marker stays");
    CHECK(access(f.marker, F_OK) == 0);
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 23976);
    cli_result_free(&r);
    fc_stop(c);
    fixture_free(&f);
}

static void test_a_marker_for_another_display_stays(void)
{
    fixture f;
    fixture_init(&f);
    fc *c = start_compositor(&f, "DP-1", 3);
    const char *extra[] = {f.log_var, "WAYLAND_DISPLAY=wayland-fake", "FAKE_APP_MARKER=60000", "FAKE_APP_EXIT=kill",
                           NULL};
    cli_result r = cli_proc_wait(cli_spawn(f.env, fake_bin(), extra, NULL));
    CHECK_INT(r.exit_code, 128 + SIGKILL);
    CHECK_CONTAINS(r.err, "supervisor: after the app exited: the display-mode marker names HDMI-A-2, which isn't "
                          "connected; it stays for later");
    CHECK(access(f.marker, F_OK) == 0);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 0);
    CHECK_INT(fc_counts_now(c).clients, 1); /* it did connect */
    cli_result_free(&r);
    fc_stop(c);
    fixture_free(&f);
}

/* "closing" (ADR 0006's amendment): the Supervisor puts the Display back
 * while the app still runs, and the restore at its exit is skipped (the
 * ticket-28 rule: after a release, a new instance may own the marker). */
static void test_closing_puts_the_display_back_while_the_app_still_runs(void)
{
    fixture f;
    fixture_init(&f);
    fc *c = start_compositor(&f, "HDMI-A-2", 3);
    const char *extra[] = {f.log_var, "WAYLAND_DISPLAY=wayland-fake", "FAKE_APP_MARKER=60000",
                           "FAKE_APP_CLOSE_THEN_SLEEP=3000", NULL};
    cli_proc *p = cli_spawn(f.env, fake_bin(), extra, NULL);
    CHECK(cli_wait_for(f.app_log, "closing sent", 5000));
    CHECK(fc_wait_applies(c, 1, 5000));
    int code = 0;
    CHECK(!cli_os_proc_wait(cli_proc_os(p), 0, &code)); /* the app has not exited */
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 7);
    CHECK_CONTAINS(r.err, "supervisor: after the app exited: put HDMI-A-2 back to 3840x2160@60.000 Hz; marker deleted");
    CHECK_INT(fc_counts_now(c).applies, 1); /* no second restore at the exit */
    CHECK_INT(fc_output_current(c, 0).refresh_mhz, 60000);
    CHECK(access(f.marker, F_OK) != 0);
    cli_result_free(&r);
    fc_stop(c);
    fixture_free(&f);
}

/* DC-20: after "closing", a marker a newer run writes is that run's; the
 * released Supervisor leaves its Display alone when the old app exits. */
static void test_a_released_supervisor_leaves_a_newer_markers_display_alone(void)
{
    fixture f;
    fixture_init(&f);
    fc *c = start_compositor(&f, "HDMI-A-2", 3);
    const char *extra[] = {f.log_var, "WAYLAND_DISPLAY=wayland-fake", "FAKE_APP_MARKER=60000",
                           "FAKE_APP_CLOSE_THEN_SLEEP=1000", NULL};
    cli_proc *p = cli_spawn(f.env, fake_bin(), extra, NULL);
    CHECK(cli_wait_for(f.app_log, "closing sent", 5000));
    CHECK(fc_wait_applies(c, 1, 5000));
    /* The Supervisor puts the mode back (the apply above), then deletes the
     * old marker, then lets go of the lock; a newer run can only start after
     * that. Wait for the marker to go before writing the newer one, or its
     * delete can land after the write (seen under ASan, 5 runs in 10). */
    for (int i = 0; i < 500 && access(f.marker, F_OK) == 0; i++)
        cli_os_sleep_ms(10);
    CHECK(access(f.marker, F_OK) != 0);
    cli_write_file(f.marker, "version=1\noutput=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=59940\n", 0600);
    cli_result r = cli_proc_wait(p);
    CHECK_INT(r.exit_code, 7);
    fc_sync(c);
    CHECK_INT(fc_counts_now(c).applies, 1);
    CHECK(access(f.marker, F_OK) == 0); /* the newer run's */
    cli_result_free(&r);
    fc_stop(c);
    fixture_free(&f);
}
#endif

int main(void)
{
    RUN(test_a_second_launch_raises_the_first_and_exits_0);
    RUN(test_sigterm_and_sigint_are_forwarded_and_the_child_waited_for);
    RUN(test_the_parent_exits_with_the_childs_status);
    RUN(test_a_leftover_marker_with_no_compositor_stays_for_the_next_start);
    RUN(test_an_unreadable_marker_is_deleted);
    RUN(test_a_stale_socket_does_not_stop_a_new_start);
    RUN(test_a_launch_while_the_app_is_closing_waits_then_starts);
    RUN(test_with_the_parent_killed_the_app_still_answers);
    RUN(test_a_closing_app_lets_a_new_launch_start_while_it_hangs);
    RUN(test_sighup_is_forwarded_as_sigterm);
    RUN(test_a_raise_whose_sender_has_gone_does_not_kill_the_app);
    RUN(test_sighup_to_the_process_group_ends_the_app_through_closing);
    RUN(test_the_supervisor_restores_before_it_writes_to_a_dead_stderr);
    RUN(test_the_childs_status_survives_sigchld_ignored_at_exec);
    RUN(test_without_a_runtime_dir_it_runs_unlocked);
    RUN(test_cli_commands_ignore_a_running_instance);
    RUN(test_bigscreen_launched_twice_raises_the_running_one);
    RUN(test_bigscreen_keeps_its_status_and_the_marker_with_no_compositor);
    RUN(test_bigscreen_with_a_dead_stderr_keeps_its_status_and_restores);
    RUN(test_the_waiting_app_ends_when_its_test_is_gone);
#ifdef BS_HAVE_FAKE_COMPOSITOR
    RUN(test_a_killed_app_has_its_display_put_back);
    RUN(test_a_display_already_back_only_loses_its_marker);
    RUN(test_a_refused_restore_keeps_the_marker);
    RUN(test_a_marker_for_another_display_stays);
    RUN(test_closing_puts_the_display_back_while_the_app_still_runs);
    RUN(test_a_released_supervisor_leaves_a_newer_markers_display_alone);
#else
    fprintf(stderr, "skipped: the Supervisor's real restore (no wayland-server here, so no fake compositor)\n");
#endif
    return test_report();
}
