/*
 * The real instance layer (src/platform/instance.c) and Supervisor
 * (src/cli/watcher_linux.c) around a fake app, for test_cli_supervisor:
 * no SDL, no display. It appends "acquiring" to $FAKE_APP_LOG as it goes
 * for the single-instance lock. Its child, in place of the app:
 *
 *   - appends "started pid=<pid>" to $FAKE_APP_LOG;
 *   - with FAKE_APP_MARKER=<refresh mHz> writes a display-mode marker for
 *     3840x2160 at that rate (FAKE_APP_MARKER=junk writes an unreadable one);
 *   - FAKE_APP_HOLDER_MS=<ms>: first forks a process without exec that keeps
 *     the "closing" pipe's write end (a library's helper, DC-11), appends
 *     "holder pid=<pid>" and lives that long (or until its owner has gone),
 *     its output on the null device;
 *   - FAKE_APP_EXIT=<n>: exits n at once; FAKE_APP_EXIT=kill: SIGKILLs itself;
 *   - FAKE_APP_CLOSE_THEN_SLEEP=<ms>: stops the raise listener, tells the
 *     Supervisor "closing", appends "closing sent", sleeps (a kernel-blocked
 *     exit) and exits 7; with FAKE_APP_PUT_BACK_MS=<ms> its closing order
 *     first "puts the Display back" for that long, appending "putting back"
 *     before and "put back" after (a slow restore, PL-11);
 *   - FAKE_APP_CLOSE_THEN_WAIT=<path>: the same, but instead of sleeping it
 *     waits for <path> to exist (the test's release, R2N-3), at most 10 s
 *     or until its owner has gone, then exits 7;
 *   - otherwise runs the raise listener on the Supervisor's socket, appends
 *     "raise token=<token>" for each request, and on SIGTERM or SIGINT
 *     appends "term <signal>" and exits 3 (SIGHUP has no handler, as in
 *     the app). FAKE_APP_LISTEN_DELAY_MS=<ms> waits that long before it
 *     listens (a slow start: requests queue on the socket meanwhile);
 *     FAKE_APP_CLOSE_ON_TERM=1 runs the closing order (bs_instance_closing)
 *     after the signal, as the app does after its closing save, and
 *     appends "closing on term".
 *     It also exits 3, appending "owner gone", once its owner has gone: the
 *     process in FAKE_APP_OWNER, by default the one that started the
 *     Supervisor (the test). A test that times out, crashes or fails before
 *     signalling it then leaves nothing running.
 * FAKE_APP_POINTER_PAIR=1 instead only compares two pointers into
 * different heap blocks with < and exits 0, or exits 2 when it was built
 * without -fsanitize=pointer-compare (test_cli_harness_linux: ASan with
 * detect_invalid_pointer_pairs stops it, Codex R3U-2).
 * Unlike bigscreen's main it leaves SIGPIPE at its default, so a test can
 * see the Supervisor's order of work on its own.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cli/watcher.h"
#include "compat.h"
#include "display/marker.h"
#include "platform/instance.h"

static int wake_pipe[2];
static volatile sig_atomic_t term_signal;

static void note(const char *fmt, ...) BS_PRINTF(1, 2);
static void note(const char *fmt, ...)
{
    const char *path = getenv("FAKE_APP_LOG");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (!f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static void wake(void)
{
    if (write(wake_pipe[1], "w", 1) < 0) {
        /* the loop below will still see the next one */
    }
}

static void on_term(int sig) { term_signal = sig; }

/* The closing order's "put the Display back", as slow as asked. */
static void put_back(void *ctx)
{
    (void)ctx;
    note("putting back");
    usleep((useconds_t)atoi(getenv("FAKE_APP_PUT_BACK_MS")) * 1000);
    note("put back");
}

static void write_marker(const char *rate)
{
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", getenv("XDG_CACHE_HOME"));
    mkdir(dir, 0700);
    strncat(dir, "/bigscreen", sizeof dir - strlen(dir) - 1);
    mkdir(dir, 0700);
    char *path = bs_display_marker_path(dir);
    if (strcmp(rate, "junk") == 0) {
        FILE *f = fopen(path, "w");
        if (f) {
            fputs("not a marker\n", f);
            fclose(f);
        }
    } else {
        bs_display_marker m = {.display = "HDMI-A-2", .width = 3840, .height = 2160, .refresh_mhz = atoi(rate)};
        bs_display_marker_write(path, &m);
    }
    free(path);
}

/* The test that owns this run, or 0. Set before the Supervisor starts the
 * child, which inherits it. */
static pid_t owner_pid(void)
{
    if (!getenv("FAKE_APP_OWNER")) {
        char pid[32];
        snprintf(pid, sizeof pid, "%d", (int)getppid());
        setenv("FAKE_APP_OWNER", pid, 1);
    }
    return (pid_t)atoi(getenv("FAKE_APP_OWNER"));
}

static bool owner_gone(pid_t owner)
{
    return owner > 1 && kill(owner, 0) != 0 && errno == ESRCH;
}

/* DC-11: a process forked without exec, which keeps every descriptor the
 * app had, the "closing" pipe's write end included. */
static void start_holder(int ms, pid_t owner)
{
    pid_t pid = fork();
    if (pid != 0) {
        if (pid > 0)
            note("holder pid=%d", (int)pid);
        return;
    }
    int null = open("/dev/null", O_RDWR);
    if (null >= 0) {
        dup2(null, 0);
        dup2(null, 1);
        dup2(null, 2);
    }
    for (int waited = 0; waited < ms && !owner_gone(owner); waited += 100)
        usleep(100 * 1000);
    _exit(0);
}

/* An invalid pointer pair, as ASan's pointer-compare sees it: < between
 * two heap blocks. 0 when nothing stopped it; 2 when built without the
 * check, so there was nothing to stop it. */
static int compare_a_pointer_pair(void)
{
#ifdef BS_TEST_POINTER_COMPARE
    char *a = malloc(16), *b = malloc(16);
    char *volatile pa = a, *volatile pb = b;
    volatile int below = pa < pb;
    printf("compared: %s\n", below ? "below" : "above");
    free(a);
    free(b);
    return 0;
#else
    return 2;
#endif
}

int main(void)
{
    if (getenv("FAKE_APP_POINTER_PAIR"))
        return compare_a_pointer_pair();
    pid_t owner = owner_pid();
    note("acquiring");
    int rc = bs_instance_acquire();
    if (rc < 0)
        rc = bs_watcher_start();
    if (rc >= 0)
        return rc;
    note("started pid=%d", (int)getpid());
    const char *marker = getenv("FAKE_APP_MARKER");
    if (marker)
        write_marker(marker);
    const char *holder = getenv("FAKE_APP_HOLDER_MS");
    if (holder)
        start_holder(atoi(holder), owner);
    const char *exit_with = getenv("FAKE_APP_EXIT");
    if (exit_with && strcmp(exit_with, "kill") == 0)
        raise(SIGKILL);
    if (exit_with)
        return atoi(exit_with);

    if (pipe(wake_pipe) != 0)
        return 99;
    struct sigaction sa = {.sa_handler = on_term};
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    const char *delay = getenv("FAKE_APP_LISTEN_DELAY_MS");
    if (delay)
        usleep((useconds_t)atoi(delay) * 1000);
    bool listening = bs_instance_listen_start();
    bs_instance_set_wake(wake);
    note("listening %s", listening ? "yes" : "no");
    const char *slow = getenv("FAKE_APP_CLOSE_THEN_SLEEP");
    const char *release = getenv("FAKE_APP_CLOSE_THEN_WAIT");
    if (slow || release) {
        bs_instance_closing(getenv("FAKE_APP_PUT_BACK_MS") ? put_back : NULL, NULL);
        note("closing sent");
        if (slow)
            usleep((useconds_t)atoi(slow) * 1000);
        for (int waited = 0; release && waited < 10000 && access(release, F_OK) != 0 && !owner_gone(owner);
             waited += 10)
            usleep(10 * 1000);
        return 7;
    }
    while (!term_signal) {
        if (owner_gone(owner)) {
            note("owner gone");
            break;
        }
        struct pollfd p = {.fd = wake_pipe[0], .events = POLLIN};
        int n = poll(&p, 1, 250);
        if (n <= 0)
            continue;
        char buf[16];
        if (read(wake_pipe[0], buf, sizeof buf) < 0)
            continue;
        char token[BS_INSTANCE_TOKEN_MAX];
        while (bs_instance_take(token))
            note("raise token=%s", token);
    }
    note("term %d", (int)term_signal);
    if (getenv("FAKE_APP_CLOSE_ON_TERM")) {
        bs_instance_closing(NULL, NULL);
        note("closing on term");
    }
    bs_instance_listen_stop();
    return 3;
}
