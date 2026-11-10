/* The real filesystem port: plain POSIX calls. */
#include "platform/platform.h"

#include <errno.h>
#include <stdbool.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/util.h"

#define MAX_SMALL_FILE (4 * 1024 * 1024)

static int fs_stat(void *self, const char *path, bs_fs_stat *out)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return errno;
    *out = (bs_fs_stat){
        .is_dir = S_ISDIR(st.st_mode),
        .size = (int64_t)st.st_size,
        .mode = (unsigned)(st.st_mode & 07777),
    };
    return 0;
}

static int fs_read_file(void *self, const char *path, char **data, size_t *len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return errno;
    size_t cap = 4096, used = 0;
    char *buf = bs_xmalloc(cap + 1);
    for (;;) {
        if (used == cap) {
            if (cap >= MAX_SMALL_FILE) {
                free(buf);
                close(fd);
                return EFBIG;
            }
            cap *= 2;
            buf = bs_xrealloc(buf, cap + 1);
        }
        ssize_t n = read(fd, buf + used, cap - used);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            int err = errno;
            free(buf);
            close(fd);
            return err;
        }
        if (n == 0)
            break;
        used += (size_t)n;
    }
    close(fd);
    buf[used] = '\0';
    *data = buf;
    *len = used;
    return 0;
}

static int write_all(int fd, const char *data, size_t len)
{
    while (len) {
        ssize_t n = write(fd, data, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return errno;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

static int fs_create_file(void *self, const char *path, const char *data, size_t len, unsigned mode)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, (mode_t)mode);
    if (fd < 0)
        return errno;
    int err = write_all(fd, data, len);
    if (close(fd) != 0 && !err)
        err = errno;
    if (err)
        unlink(path);
    return err;
}

static int fs_make_dirs(void *self, const char *path, unsigned mode)
{
    char *p = bs_xstrdup(path);
    int err = 0;
    for (char *q = p + 1;; q++) {
        if (*q != '/' && *q != '\0')
            continue;
        char saved = *q;
        *q = '\0';
        if (mkdir(p, (mode_t)mode) != 0 && errno != EEXIST) {
            err = errno;
            break;
        }
        *q = saved;
        if (!saved)
            break;
    }
    if (!err) {
        struct stat st;
        if (stat(p, &st) != 0)
            err = errno;
        else if (!S_ISDIR(st.st_mode))
            err = ENOTDIR;
    }
    free(p);
    return err;
}

static int fs_probe_writable_dir(void *self, const char *path)
{
    char *probe = bs_path_join(BS_PATH_POSIX, path, ".bigscreen-write-test-XXXXXX");
    int fd = mkstemp(probe);
    int err = fd < 0 ? errno : 0;
    if (fd >= 0) {
        close(fd);
        unlink(probe);
    }
    free(probe);
    return err;
}

static int fs_probe_readable(void *self, const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return errno;
    char buf[4096];
    int err = 0;
    while (read(fd, buf, sizeof buf) < 0) {
        if (errno != EINTR) {
            err = errno;
            break;
        }
    }
    close(fd);
    return err;
}

static int fs_list_subdirs(void *self, const char *path, char ***names, size_t *count)
{
    *names = NULL;
    *count = 0;
    DIR *d = opendir(path);
    if (!d)
        return errno;
    size_t cap = 0;
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        bool dir = e->d_type == DT_DIR;
        if (e->d_type == DT_UNKNOWN) {
            struct stat st;
            dir = fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode);
        }
        if (!dir)
            continue;
        if (*count == cap) {
            cap = cap ? cap * 2 : 16;
            *names = bs_xrealloc(*names, cap * sizeof **names);
        }
        (*names)[(*count)++] = bs_xstrdup(e->d_name);
        errno = 0;
    }
    int err = errno;
    closedir(d);
    return err;
}

/* ---- probe_start: one short-lived thread per probe --------------------------
 * A probe on a hung CIFS mount can block for minutes; it must not freeze the
 * window or each other, so each runs on its own detached thread, queues its
 * answer, and wakes the loop (bs_posix_fs_set_wake), which drains the queue
 * into the core (bs_posix_fs_drain). */

typedef struct probe_job {
    char *path;
    uint64_t id;
} probe_job;

typedef struct probe_answer {
    uint64_t id;
    int err;
} probe_answer;

static pthread_mutex_t probe_lock = PTHREAD_MUTEX_INITIALIZER;
static probe_answer *answers;
static size_t answer_count, answer_cap;
static void (*probe_wake)(void);

void bs_posix_fs_set_wake(void (*wake)(void))
{
    pthread_mutex_lock(&probe_lock);
    probe_wake = wake;
    pthread_mutex_unlock(&probe_lock);
}

static void *probe_thread(void *arg)
{
    probe_job *job = arg;
    int err = fs_probe_readable(NULL, job->path);
    pthread_mutex_lock(&probe_lock);
    if (answer_count == answer_cap) {
        answer_cap = answer_cap ? answer_cap * 2 : 8;
        answers = bs_xrealloc(answers, answer_cap * sizeof *answers);
    }
    answers[answer_count++] = (probe_answer){job->id, err};
    void (*wake)(void) = probe_wake;
    pthread_mutex_unlock(&probe_lock);
    if (wake)
        wake();
    free(job->path);
    free(job);
    return NULL;
}

static void fs_probe_start(void *self, const char *path, uint64_t id)
{
    probe_job *job = bs_xmalloc(sizeof *job);
    *job = (probe_job){.path = bs_xstrdup(path), .id = id};
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&thread, &attr, probe_thread, job);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        /* Can't start a thread: answer with the failure rather than never. */
        free(job->path);
        free(job);
        pthread_mutex_lock(&probe_lock);
        if (answer_count == answer_cap) {
            answer_cap = answer_cap ? answer_cap * 2 : 8;
            answers = bs_xrealloc(answers, answer_cap * sizeof *answers);
        }
        answers[answer_count++] = (probe_answer){id, rc};
        void (*wake)(void) = probe_wake;
        pthread_mutex_unlock(&probe_lock);
        if (wake)
            wake();
    }
}

size_t bs_posix_fs_drain(void (*deliver)(void *ctx, uint64_t id, int err), void *ctx)
{
    size_t n = 0;
    for (;;) {
        pthread_mutex_lock(&probe_lock);
        if (!answer_count) {
            pthread_mutex_unlock(&probe_lock);
            return n;
        }
        probe_answer a = answers[0];
        memmove(answers, answers + 1, --answer_count * sizeof *answers);
        pthread_mutex_unlock(&probe_lock);
        deliver(ctx, a.id, a.err);
        n++;
    }
}

static const bs_fs_port posix_fs = {
    .self = NULL,
    .stat = fs_stat,
    .read_file = fs_read_file,
    .create_file = fs_create_file,
    .make_dirs = fs_make_dirs,
    .probe_writable_dir = fs_probe_writable_dir,
    .probe_readable = fs_probe_readable,
    .list_subdirs = fs_list_subdirs,
    .probe_start = fs_probe_start,
    .path_style = BS_PATH_POSIX,
};

const bs_fs_port *bs_posix_fs(void) { return &posix_fs; }
