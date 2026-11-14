/* The fs port's asynchronous start check on POSIX (src/platform/fs_probe.c
 * over fs_posix.c): the answer comes from a thread, and carries the
 * share's state decided there (bs_fs_probe_classify), so the core asks the
 * share nothing more. test_fs_win32.c has the same pair for Windows. */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "core/util.h"
#include "osfile_test_os.h"
#include "osfile/mono.h"
#include "platform/fs_probe.h"
#include "platform/platform.h"

static char *dir;
static const bs_fs_port *fs;

static char *path_in(const char *name) { return bs_path_join(BS_PATH_POSIX, dir, name); }

static void deliver(void *ctx, uint64_t id, const bs_fs_probe_result *result)
{
    bs_fs_probe_result *answers = ctx;
    answers[id] = *result;
}

/* Waits up to 5 s for `want` answers. */
static size_t drain_answers(bs_fs_probe_result *answers, size_t want)
{
    size_t got = 0;
    for (int i = 0; i < 500 && got < want; i++) {
        got += bs_fs_probe_drain(deliver, answers);
        if (got < want)
            nanosleep(&(struct timespec){.tv_nsec = 10 * 1000 * 1000}, NULL);
    }
    return got;
}

static void test_probe_start_answers_from_a_thread(void)
{
    char *there = path_in("there.mkv");
    char *gone = path_in("gone.mkv");
    CHECK_INT(fs->create_file(fs->self, there, "v", 1, 0600), 0);
    bs_fs_probe_result answers[2] = {{.err = -1}, {.err = -1}};
    fs->probe_start(fs->self, there, dir, 0);
    fs->probe_start(fs->self, gone, NULL, 1);
    CHECK_INT(drain_answers(answers, 2), 2);
    CHECK_INT(answers[0].err, 0);
    CHECK(answers[0].share_up);
    CHECK_INT(answers[0].root_err, -1);
    CHECK_INT(answers[1].err, ENOENT);
    CHECK(!answers[1].share_up); /* no share root: down */
    free(gone);
    free(there);
}

static void test_probe_start_reports_the_share_with_the_file(void)
{
    char *root = path_in("share");
    char *movies = bs_path_join(BS_PATH_POSIX, root, "Movies");
    CHECK_INT(fs->make_dirs(fs->self, movies, 0700), 0);
    char *missing = bs_path_join(BS_PATH_POSIX, movies, "gone.mkv");
    char *empty = path_in("empty");
    CHECK_INT(fs->make_dirs(fs->self, empty, 0700), 0);
    char *on_empty = bs_path_join(BS_PATH_POSIX, empty, "Dune/dune.mkv");
    bs_fs_probe_result answers[2] = {{.err = -1}, {.err = -1}};
    fs->probe_start(fs->self, missing, root, 0);
    fs->probe_start(fs->self, on_empty, empty, 1);
    CHECK_INT(drain_answers(answers, 2), 2);
    CHECK_INT(answers[0].err, ENOENT);
    CHECK(answers[0].share_up); /* the file's own folder is there */
    CHECK_INT(answers[0].root_err, 0);
    CHECK_INT(answers[1].err, ENOENT);
    CHECK(!answers[1].share_up); /* an empty mount point: the share */
    free(on_empty);
    free(empty);
    free(missing);
    free(movies);
    free(root);
}

/* ---- Ticket 226: a slow Media Share never reaches the drain ------------------- */

/* The POSIX port with every share call 200 ms slow, counting the calls made
 * on the thread that drains (the loop's, here the test's). */
static pthread_t drain_thread;
static atomic_int calls, calls_on_drain_thread;

static void slow_call(void)
{
    atomic_fetch_add(&calls, 1);
    if (pthread_equal(pthread_self(), drain_thread))
        atomic_fetch_add(&calls_on_drain_thread, 1);
    nanosleep(&(struct timespec){.tv_nsec = 200 * 1000 * 1000}, NULL);
}

static int slow_stat(void *self, const char *path, bs_fs_stat *out)
{
    slow_call();
    return fs->stat(self, path, out);
}

static int slow_probe_readable(void *self, const char *path)
{
    slow_call();
    return fs->probe_readable(self, path);
}

static int slow_list_subdirs(void *self, const char *path, char ***names, size_t *count)
{
    slow_call();
    return fs->list_subdirs(self, path, names, count);
}

static bs_fs_port slow_fs;

static void slow_probe_start(void *self, const char *path, const char *share_root, uint64_t id)
{
    (void)self;
    bs_fs_probe_start(&slow_fs, path, share_root, id);
}

static void test_the_drain_asks_a_slow_share_nothing(void)
{
    slow_fs = *fs;
    slow_fs.stat = slow_stat;
    slow_fs.probe_readable = slow_probe_readable;
    slow_fs.list_subdirs = slow_list_subdirs;
    slow_fs.probe_start = slow_probe_start;
    drain_thread = pthread_self();
    char *root = path_in("slow");
    char *movies = bs_path_join(BS_PATH_POSIX, root, "Movies");
    CHECK_INT(fs->make_dirs(fs->self, movies, 0700), 0);
    char *there = bs_path_join(BS_PATH_POSIX, movies, "there.mkv");
    CHECK_INT(fs->create_file(fs->self, there, "v", 1, 0600), 0);
    char *gone = bs_path_join(BS_PATH_POSIX, movies, "gone.mkv");
    /* The start-up's sample files, one per folder: some there, some not
     * (each of those asks the share three more things). */
    enum { PROBES = 8 };
    bs_fs_probe_result answers[PROBES];
    for (int i = 0; i < PROBES; i++) {
        answers[i] = (bs_fs_probe_result){.err = -1};
        slow_fs.probe_start(slow_fs.self, i % 2 ? gone : there, root, (uint64_t)i);
    }
    size_t got = 0;
    double worst_ms = 0;
    for (int i = 0; i < 500 && got < PROBES; i++) {
        int64_t t0 = bs_mono_ns();
        got += bs_fs_probe_drain(deliver, answers);
        double took = (double)(bs_mono_ns() - t0) / 1e6;
        worst_ms = took > worst_ms ? took : worst_ms;
        if (got < PROBES)
            nanosleep(&(struct timespec){.tv_nsec = 10 * 1000 * 1000}, NULL);
    }
    CHECK_INT(got, PROBES);
    CHECK_INT(atomic_load(&calls), PROBES / 2 * 1 + PROBES / 2 * 3); /* readable; readable, root, folder */
    CHECK_INT(atomic_load(&calls_on_drain_thread), 0);
    CHECK(worst_ms < 50); /* each share call takes 200 */
    for (int i = 0; i < PROBES; i++) {
        CHECK_INT(answers[i].err, i % 2 ? ENOENT : 0);
        CHECK(answers[i].share_up);
    }
    free(gone);
    free(there);
    free(movies);
    free(root);
}

int main(void)
{
    fs = bs_posix_fs();
    dir = osfile_test_temp_dir();
    RUN(test_probe_start_answers_from_a_thread);
    RUN(test_probe_start_reports_the_share_with_the_file);
    RUN(test_the_drain_asks_a_slow_share_nothing);
    osfile_test_remove_dir(dir);
    free(dir);
    return test_report();
}
