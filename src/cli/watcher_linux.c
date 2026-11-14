/* The watcher on Linux, the Supervisor; see watcher.h. libc, the instance
 * layer and the display library only. */
#include "cli/watcher.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "display/backstop.h"
#include "display/display_os.h"
#include "display/marker.h"
#include "osfile/mono.h"
#include "platform/instance.h"

static volatile sig_atomic_t child_pid;
static int closing_r = -1; /* the supervisor's end of the "closing" pipe */
static int closing_w = -1; /* the app's end */

/* In the child, from bs_instance_closing once the lock is let go: tell the
 * supervisor "closing". */
static void send_closing(void)
{
    if (closing_w >= 0) {
        if (write(closing_w, "closing\n", 8) < 0) {
            /* the supervisor is gone; nobody to tell */
        }
        close(closing_w);
    }
    closing_w = -1;
}

/* SIGHUP goes on as SIGTERM: the app handles SIGTERM and SIGINT (its
 * closing save), not SIGHUP. */
static void forward(int sig)
{
    if (child_pid > 0)
        kill(child_pid, sig == SIGHUP ? SIGTERM : sig);
}

/* A pidfd for the child (Linux 5.3 and later), which turns readable when it
 * exits, or -1. Called through syscall() so an older libc builds too. */
static int child_pidfd(pid_t pid)
{
    long fd = syscall(SYS_pidfd_open, pid, 0);
    if (fd >= 0)
        fcntl((int)fd, F_SETFD, FD_CLOEXEC);
    return fd >= 0 ? (int)fd : -1;
}

static void restore_leftover_mode(void)
{
    char detail[256], *error = NULL;
    bs_paths paths; /* the app's own rule (core/paths.c), so the same marker */
    if (!bs_instance_os_paths(&paths))
        return;
    char *marker = bs_display_marker_path(paths.dirs.cache);
    bs_paths_free(&paths);
    struct stat st;
    if (stat(marker, &st) == 0) {
        /* One deadline for connecting and the restore (Codex PX-4): a
         * compositor that accepts the connection and answers nothing ends
         * the wait with the marker kept, so the lock is let go in time
         * (BS_DISPLAY_CLOSING_HOLD_MS counts this wait once). */
        int64_t start = bs_mono_ns();
        bs_display_answers answers = {0};
        bs_display_os *os = bs_display_os_open_within(&answers, BS_DISPLAY_SUPERVISOR_RESTORE_MS, &error);
        int64_t left = BS_DISPLAY_SUPERVISOR_RESTORE_MS - (bs_mono_ns() - start) / 1000000;
        bs_display_restore r = bs_display_restore_marker(os, &answers, marker, left > 0 ? (int)left : 0, detail,
                                                         sizeof detail);
        bs_instance_say(r == BS_DISPLAY_RESTORE_FAILED ? "warn" : "info", "after the app exited: %s%s%s", detail,
                        error ? "; " : "", error ? error : "");
        bs_display_os_close(os);
        free(error);
    }
    free(marker);
}

int bs_watcher_start(void)
{
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) == 0) {
        closing_r = pipefd[0];
        closing_w = pipefd[1];
    }
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGTERM);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGHUP);
    sigprocmask(SIG_BLOCK, &block, &old);
    /* An ignored SIGCHLD survives exec (a launcher can leave it so); the
     * kernel would then reap the child and the wait below find no status. */
    signal(SIGCHLD, SIG_DFL);
    pid_t pid = fork();
    if (pid <= 0) { /* the child, or no fork: carry on into the app unsupervised */
        if (pid < 0)
            bs_instance_say("warn", "can't start the supervisor (%s); running without it", strerror(errno));
        /* A closing terminal sends SIGHUP to the whole process group, the
         * app too. Only a supervised app ignores it: the Supervisor sends it
         * on as SIGTERM, which takes the app through its closing save. With
         * no Supervisor, SIGHUP keeps its default (nothing would end the
         * app otherwise). Set before the unblock, so one already pending is
         * dropped. */
        if (pid == 0)
            signal(SIGHUP, SIG_IGN);
        sigprocmask(SIG_SETMASK, &old, NULL);
        if (closing_r >= 0)
            close(closing_r);
        closing_r = -1;
        if (pid < 0 && closing_w >= 0)
            close(closing_w), closing_w = -1;
        bs_instance_set_release_hook(send_closing);
        return -1;
    }
    bs_instance_listen_stop(); /* the child's now: a dead child refuses connections */
    child_pid = pid;
    if (closing_w >= 0)
        close(closing_w);
    closing_w = -1;
    struct sigaction sa = {.sa_handler = forward};
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigprocmask(SIG_SETMASK, &old, NULL);

    /* "closing": the app has saved and put the display back and let go of
     * its copies of the lock and socket (ADR 0006's amendment). Put back any
     * leftover mode, remove the socket and drop the lock while we still
     * hold it, so a new launch starts fresh; then carry on waiting for the
     * (maybe kernel-blocked) child. EOF without "closing" is the child
     * having exited or crashed: nothing to do early. The child itself is
     * waited on beside the pipe (DC-11): a process forked from the app
     * without exec keeps the pipe's write end, and its EOF with it. */
    int pidfd = child_pidfd(pid);
    bool released = false;
    char word[16];
    while (closing_r >= 0) {
        struct pollfd pfd[2] = {{.fd = closing_r, .events = POLLIN}, {.fd = pidfd, .events = POLLIN}};
        if (poll(pfd, pidfd >= 0 ? 2 : 1, -1) < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (!pfd[0].revents)
            break; /* the child has exited without "closing" */
        ssize_t n = read(closing_r, word, sizeof word);
        if (n < 0 && errno == EINTR)
            continue;
        if (n > 0) {
            restore_leftover_mode();
            bs_instance_os_raise_endpoint_remove();
            bs_instance_os_lock_release();
            released = true;
        }
        break;
    }
    if (closing_r >= 0)
        close(closing_r);
    closing_r = -1;
    if (pidfd >= 0)
        close(pidfd);

    /* Wait without reaping, so the pid can't be reused while forward()
     * may still signal it. */
    siginfo_t info;
    while (waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT) != 0 && errno == EINTR) {
    }
    child_pid = 0;
    int status = 0;
    pid_t got;
    while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {
    }
    bool waited = got == pid;
    int rc = !waited ? 1 : WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    /* Put the display back before writing anything: a line about the app's
     * death goes to stderr, which may be a pipe nobody reads any more. */
    if (!released) { /* after a release, a new instance may own the marker and the socket */
        restore_leftover_mode();
        bs_instance_os_raise_endpoint_remove(); /* still under the lock, so still ours */
    }
    if (waited && WIFSIGNALED(status))
        bs_instance_say("warn", "the app was killed by signal %d", WTERMSIG(status));
    return rc;
}
