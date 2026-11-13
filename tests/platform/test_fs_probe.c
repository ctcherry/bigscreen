/* The fs port's asynchronous start check on POSIX (src/platform/fs_probe.c
 * over fs_posix.c): the answer comes from a thread, and carries the
 * share's state decided there (bs_fs_probe_classify), so the core asks the
 * share nothing more. test_fs_win32.c has the same pair for Windows. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../test.h"
#include "core/util.h"
#include "osfile_test_os.h"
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

int main(void)
{
    fs = bs_posix_fs();
    dir = osfile_test_temp_dir();
    RUN(test_probe_start_answers_from_a_thread);
    RUN(test_probe_start_reports_the_share_with_the_file);
    osfile_test_remove_dir(dir);
    free(dir);
    return test_report();
}
