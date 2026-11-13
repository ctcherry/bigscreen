/* The POSIX fs port (src/platform/fs_posix.c), to match test_fs_win32.c:
 * list_subdirs (folders only, no symlinks, a file system that gives
 * DT_UNKNOWN, an entry deleted meanwhile, a listing that fails partway),
 * make_dirs over a file, read_file's 4 MB cap, probing a folder, and a
 * probe whose thread can't be started.
 *
 * DT_UNKNOWN and a failing readdir can't be had from tmpfs or ext4, so
 * this test defines readdir itself: the port's call resolves to it at link
 * time, and it passes through to libc's unless a test asks it to lie. */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../test.h"
#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/platform.h"

static char *dir;
static const bs_fs_port *fs;

/* ---- readdir, as the tests want it ------------------------------------------ */

static enum {
    READDIR_REAL,
    READDIR_UNKNOWN,        /* every d_type DT_UNKNOWN */
    READDIR_UNKNOWN_GHOST,  /* that, and a last entry that's already gone */
    READDIR_FAIL_AFTER_ONE, /* EIO after the first folder */
} readdir_mode;
static int readdir_calls;
static struct dirent ghost;

/* With _FILE_OFFSET_BITS=64 glibc's header names this readdir64, for the
 * port's call and this definition alike; the real one is found the same
 * way. */
struct dirent *readdir(DIR *d)
{
    static struct dirent *(*real)(DIR *);
    if (!real)
        *(void **)&real = dlsym(RTLD_NEXT, sizeof(off_t) == 8 ? "readdir64" : "readdir");
    readdir_calls++;
    struct dirent *e = real(d);
    switch (readdir_mode) {
    case READDIR_REAL:
        break;
    case READDIR_FAIL_AFTER_ONE:
        while (e && (e->d_type != DT_DIR || e->d_name[0] == '.'))
            e = real(d);
        if (readdir_calls > 1 && e) {
            errno = EIO;
            return NULL;
        }
        break;
    case READDIR_UNKNOWN_GHOST:
        if (!e && !ghost.d_name[0]) {
            snprintf(ghost.d_name, sizeof ghost.d_name, "deleted-meanwhile");
            ghost.d_type = DT_UNKNOWN;
            return &ghost;
        }
        /* fall through */
    case READDIR_UNKNOWN:
        if (e)
            e->d_type = DT_UNKNOWN;
        break;
    }
    return e;
}

static void readdir_as(int mode)
{
    readdir_mode = mode;
    readdir_calls = 0;
    memset(&ghost, 0, sizeof ghost);
}

/* ---- Helpers ------------------------------------------------------------------ */

static char *path_in(const char *name) { return bs_path_join(BS_PATH_POSIX, dir, name); }

static void write_file(const char *path, const char *data, size_t len)
{
    CHECK_INT(fs->create_file(fs->self, path, data, len, 0600), 0);
}

static void free_names(char **names, size_t count)
{
    for (size_t i = 0; i < count; i++)
        free(names[i]);
    free(names);
}

static bool has(char **names, size_t count, const char *name)
{
    for (size_t i = 0; i < count; i++)
        if (strcmp(names[i], name) == 0)
            return true;
    return false;
}

/* <dir>/TV with two folders, a file and a symlink to a folder. */
static char *make_tv(void)
{
    char *root = path_in("TV");
    char *a = path_in("TV/S\xc3\xa9ries");
    char *b = path_in("TV/Shows");
    char *f = path_in("TV/readme.txt");
    char *link = path_in("TV/link");
    CHECK_INT(fs->make_dirs(fs->self, a, 0700), 0);
    CHECK_INT(fs->make_dirs(fs->self, b, 0700), 0);
    write_file(f, "x", 1);
    CHECK(symlink(b, link) == 0);
    free(link);
    free(f);
    free(b);
    free(a);
    return root;
}

static void check_tv(char **names, size_t count)
{
    CHECK_INT(count, 2);
    CHECK(has(names, count, "S\xc3\xa9ries"));
    CHECK(has(names, count, "Shows"));
    CHECK(!has(names, count, "link")); /* symlinks aren't followed */
}

/* ---- list_subdirs ------------------------------------------------------------- */

static void test_list_subdirs_lists_folders_only(void)
{
    char *root = make_tv();
    char **names = NULL;
    size_t count = 0;
    CHECK_INT(fs->list_subdirs(fs->self, root, &names, &count), 0);
    check_tv(names, count);
    free_names(names, count);
    char *f = path_in("TV/readme.txt");
    CHECK_INT(fs->list_subdirs(fs->self, f, &names, &count), ENOTDIR);
    char *missing = path_in("TV/nope");
    CHECK_INT(fs->list_subdirs(fs->self, missing, &names, &count), ENOENT);
    char *empty = path_in("TV/Shows");
    CHECK_INT(fs->list_subdirs(fs->self, empty, &names, &count), 0);
    CHECK_INT(count, 0);
    free(empty);
    free(missing);
    free(f);
    free(root);
}

/* A file system that gives DT_UNKNOWN (some network and FUSE mounts):
 * each entry is looked at, and the answer is the same. */
static void test_list_subdirs_with_dt_unknown(void)
{
    char *root = path_in("TV");
    char **names = NULL;
    size_t count = 0;
    readdir_as(READDIR_UNKNOWN);
    CHECK_INT(fs->list_subdirs(fs->self, root, &names, &count), 0);
    readdir_as(READDIR_REAL);
    check_tv(names, count);
    free_names(names, count);
    free(root);
}

/* PL-14: an entry deleted between readdir and its fstatat, last in the
 * listing, must not turn the listing's end into an error. */
static void test_an_entry_deleted_meanwhile_is_not_an_error(void)
{
    char *root = path_in("TV");
    char **names = NULL;
    size_t count = 0;
    readdir_as(READDIR_UNKNOWN_GHOST);
    CHECK_INT(fs->list_subdirs(fs->self, root, &names, &count), 0);
    readdir_as(READDIR_REAL);
    check_tv(names, count);
    free_names(names, count);
    free(root);
}

/* PL-14: a listing that fails partway returns the error and no names (the
 * callers skip the names on error, so any left would leak). */
static void test_a_listing_that_fails_partway_lists_nothing(void)
{
    char *root = path_in("TV");
    char **names = NULL;
    size_t count = 0;
    readdir_as(READDIR_FAIL_AFTER_ONE);
    CHECK_INT(fs->list_subdirs(fs->self, root, &names, &count), EIO);
    readdir_as(READDIR_REAL);
    CHECK_INT(count, 0);
    CHECK(names == NULL);
    free_names(names, count);
    free(root);
}

/* ---- make_dirs, read_file, probes ---------------------------------------------- */

static void test_make_dirs_creates_every_level_and_not_over_a_file(void)
{
    char *deep = path_in("a/b/c");
    CHECK_INT(fs->make_dirs(fs->self, deep, 0700), 0);
    bs_fs_stat st;
    CHECK_INT(fs->stat(fs->self, deep, &st), 0);
    CHECK(st.is_dir);
    CHECK_INT(fs->make_dirs(fs->self, deep, 0700), 0); /* already there */
    char *file = path_in("a/file");
    write_file(file, "x", 1);
    char *under = path_in("a/file/sub");
    CHECK_INT(fs->make_dirs(fs->self, under, 0700), ENOTDIR);
    CHECK_INT(fs->make_dirs(fs->self, file, 0700), ENOTDIR);
    free(under);
    free(file);
    free(deep);
}

/* read_file is for small files (the config, an API key file): up to 4 MB. */
static void test_read_file_stops_past_4_mb(void)
{
    size_t limit = 4u * 1024 * 1024;
    char *data = malloc(limit + 1);
    CHECK(data != NULL);
    if (!data)
        return;
    memset(data, 'k', limit + 1);
    char *small = path_in("just-under");
    char *big = path_in("just-over");
    write_file(small, data, limit - 1);
    write_file(big, data, limit + 1);
    char *got = NULL;
    size_t len = 0;
    CHECK_INT(fs->read_file(fs->self, small, &got, &len), 0);
    CHECK(len == limit - 1 && got && got[len] == '\0');
    free(got);
    got = NULL;
    CHECK_INT(fs->read_file(fs->self, big, &got, &len), EFBIG);
    CHECK(got == NULL);
    free(big);
    free(small);
    free(data);
}

/* Reading a folder as a file is EISDIR, as on Windows (PL-21). */
static void test_probing_a_folder_is_eisdir(void)
{
    CHECK_INT(fs->probe_readable(fs->self, dir), EISDIR);
}

static void *no_work(void *arg) { return arg; }

static int probe_answer = -1;
static uint64_t probe_id;

static void deliver(void *ctx, uint64_t id, const bs_fs_probe_result *result)
{
    (void)ctx;
    probe_id = id;
    probe_answer = result->err;
}

/* PL-23: when no thread can be started for a probe, the answer is still
 * the file's (here, fine), not the thread's EAGAIN. RLIMIT_NPROC stops
 * new threads for an ordinary user; root (or CAP_SYS_RESOURCE) ignores
 * it, so the test says so and checks the threaded answer instead. */
static void test_a_probe_whose_thread_cant_start_still_checks_the_file(void)
{
    char *file = path_in("movie.mkv");
    write_file(file, "video", 5);
    struct rlimit old;
    getrlimit(RLIMIT_NPROC, &old);
    struct rlimit none = {.rlim_cur = 0, .rlim_max = old.rlim_max};
    bool limited = setrlimit(RLIMIT_NPROC, &none) == 0;
    pthread_t t;
    bool stops_threads = limited && pthread_create(&t, NULL, no_work, NULL) != 0;
    if (!stops_threads)
        fprintf(stderr, "  (RLIMIT_NPROC doesn't stop threads here: the threaded probe is checked)\n");
    if (limited && !stops_threads)
        pthread_join(t, NULL);
    fs->probe_start(fs->self, file, NULL, 42);
    if (limited)
        setrlimit(RLIMIT_NPROC, &old);
    for (int i = 0; i < 200 && !bs_fs_probe_drain(deliver, NULL); i++)
        usleep(10 * 1000);
    CHECK(probe_id == 42);
    CHECK_INT(probe_answer, 0);
    free(file);
}

/* ---- The clock ------------------------------------------------------------------ */

static void test_the_clock_moves_forward(void)
{
    const bs_clock_port *clock = bs_host_clock();
    int64_t a = clock->monotonic_ms(clock->self);
    usleep(20 * 1000);
    CHECK(clock->monotonic_ms(clock->self) >= a + 15);
}

int main(void)
{
    const char *tmp = getenv("TMPDIR");
    char *base = bs_xasprintf("%s/bigscreen-test-fs-XXXXXX", tmp && tmp[0] == '/' ? tmp : "/tmp");
    dir = mkdtemp(base);
    if (!dir) {
        fprintf(stderr, "can't make a temp folder\n");
        return 1;
    }
    fs = bs_host_fs();
    RUN(test_list_subdirs_lists_folders_only);
    RUN(test_list_subdirs_with_dt_unknown);
    RUN(test_an_entry_deleted_meanwhile_is_not_an_error);
    RUN(test_a_listing_that_fails_partway_lists_nothing);
    RUN(test_make_dirs_creates_every_level_and_not_over_a_file);
    RUN(test_read_file_stops_past_4_mb);
    RUN(test_probing_a_folder_is_eisdir);
    RUN(test_a_probe_whose_thread_cant_start_still_checks_the_file);
    RUN(test_the_clock_moves_forward);
    char *rm = bs_xasprintf("rm -rf '%s'", dir);
    if (system(rm) != 0)
        fprintf(stderr, "couldn't remove %s\n", dir);
    free(rm);
    free(base);
    return test_report();
}
