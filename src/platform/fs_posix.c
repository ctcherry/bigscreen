/* The real filesystem port: plain POSIX calls. */
#include "platform/platform.h"

#include <errno.h>
#include <stdbool.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/util.h"
#include "platform/fs_probe.h"

#define MAX_SMALL_FILE (4 * 1024 * 1024)

static int fs_stat(void *self, const char *path, bs_fs_stat *out)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return errno;
    *out = (bs_fs_stat){
        .is_dir = S_ISDIR(st.st_mode),
        .size = (int64_t)st.st_size,
        .others_can_read = (st.st_mode & 077) != 0,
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
    /* errno is reset before each readdir, the only way to tell its end from
     * its failure; a failed fstatat on the way (an entry deleted meanwhile)
     * must not read as the listing's error (PL-14). */
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e)
            break;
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
    }
    int err = errno;
    closedir(d);
    if (err)
        bs_fs_names_free(names, count);
    return err;
}

static const bs_fs_port posix_fs;

/* The start check on its own thread, over this port's members (fs_probe.c). */
static void fs_probe_start(void *self, const char *path, const char *share_root, uint64_t id)
{
    (void)self;
    bs_fs_probe_start(&posix_fs, path, share_root, id);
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
const bs_fs_port *bs_host_fs(void) { return &posix_fs; }
