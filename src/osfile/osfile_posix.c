/* Platform file I/O on POSIX; see osfile.h. */
#include "osfile/osfile.h"
#include "osfile/osfile_os.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static FILE *open_stream(const char *path, int flags, unsigned mode, const char *fmode)
{
    int fd = open(path, flags | O_CLOEXEC, (mode_t)mode);
    if (fd < 0)
        return NULL;
    FILE *f = fdopen(fd, fmode);
    if (!f) {
        int err = errno;
        close(fd);
        errno = err;
    }
    return f;
}

FILE *bs_osfile_open_read(const char *path) { return open_stream(path, O_RDONLY, 0, "rb"); }

FILE *bs_osfile_open_append(const char *path, unsigned mode)
{
    return open_stream(path, O_WRONLY | O_CREAT | O_APPEND, mode, "ab");
}

FILE *bs_osfile_create_new(const char *path, unsigned mode)
{
    return open_stream(path, O_WRONLY | O_CREAT | O_EXCL, mode, "wb");
}

/* ---- Atomic replace --------------------------------------------------------- */

static atomic_uint temp_counter;

int bs_osfile_replace_begin(bs_osfile_replace *r, const char *path, unsigned mode)
{
    *r = (bs_osfile_replace){0};
    size_t n = strlen(path) + 48;
    for (int attempt = 0; attempt < 100; attempt++) {
        char *tmp = malloc(n);
        if (!tmp)
            abort();
        snprintf(tmp, n, "%s.tmp-%ld-%u", path, (long)getpid(), atomic_fetch_add(&temp_counter, 1));
        FILE *f = bs_osfile_create_new(tmp, mode);
        if (f) {
            r->file = f;
            r->tmp = tmp;
            r->path = strdup(path);
            if (!r->path)
                abort();
            return 0;
        }
        int err = errno;
        free(tmp);
        if (err != EEXIST)
            return err;
    }
    return EEXIST;
}

static void release(bs_osfile_replace *r)
{
    free(r->tmp);
    free(r->path);
    *r = (bs_osfile_replace){0};
}

/* Makes a rename in path's folder durable: the folder's entry is what a
 * power cut can lose once the file's data is synced (DC-16). A filesystem
 * that can't sync a folder (EINVAL) has nothing more to do. */
static int sync_parent(const char *path)
{
    const char *slash = strrchr(path, '/');
    char *dir = slash ? strndup(path, slash == path ? 1 : (size_t)(slash - path)) : strdup(".");
    if (!dir)
        abort();
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    free(dir);
    if (fd < 0)
        return errno;
    int err = fsync(fd) == 0 || errno == EINVAL ? 0 : errno;
    close(fd);
    return err;
}

int bs_osfile_replace_commit(bs_osfile_replace *r, bool sync)
{
    int err = 0;
    errno = 0;
    if (fflush(r->file) != 0 || ferror(r->file))
        err = errno ? errno : EIO;
    if (!err && sync && fsync(fileno(r->file)) != 0)
        err = errno;
    if (fclose(r->file) != 0 && !err)
        err = errno;
    if (!err && rename(r->tmp, r->path) != 0)
        err = errno;
    if (err)
        unlink(r->tmp);
    else if (sync)
        err = sync_parent(r->path);
    release(r);
    return err;
}

void bs_osfile_replace_abort(bs_osfile_replace *r)
{
    fclose(r->file);
    unlink(r->tmp);
    release(r);
}

int bs_osfile_remove(const char *path) { return unlink(path) == 0 ? 0 : errno; }

int bs_osfile_rename(const char *from, const char *to) { return rename(from, to) == 0 ? 0 : errno; }

int bs_osfile_size(const char *path, long long *size)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return errno;
    if (S_ISDIR(st.st_mode))
        return EISDIR;
    *size = (long long)st.st_size;
    return 0;
}

int bs_osfile_dir_usage(const char *dir, size_t *files, long long *bytes)
{
    *files = 0;
    *bytes = 0;
    DIR *d = opendir(dir);
    if (!d)
        return errno;
    for (struct dirent *e; (e = readdir(d));) {
        struct stat st;
        if (e->d_name[0] == '.' || bs_osfile_is_temp(e->d_name) || fstatat(dirfd(d), e->d_name, &st, 0) != 0 ||
            !S_ISREG(st.st_mode))
            continue;
        (*files)++;
        *bytes += (long long)st.st_size;
    }
    closedir(d);
    return 0;
}

int bs_osfile_list_files(const char *dir, bs_osfile_entry **entries, size_t *count)
{
    *entries = NULL;
    *count = 0;
    DIR *d = opendir(dir);
    if (!d)
        return errno;
    size_t cap = 0;
    int err = 0;
    for (struct dirent *e; (e = readdir(d));) {
        struct stat st;
        if (e->d_name[0] == '.' || fstatat(dirfd(d), e->d_name, &st, 0) != 0 || !S_ISREG(st.st_mode))
            continue;
        if (*count == cap) {
            cap = cap ? cap * 2 : 16;
            bs_osfile_entry *more = realloc(*entries, cap * sizeof **entries);
            if (!more) {
                err = ENOMEM;
                break;
            }
            *entries = more;
        }
        char *name = strdup(e->d_name);
        if (!name) {
            err = ENOMEM;
            break;
        }
        (*entries)[(*count)++] = (bs_osfile_entry){
            .name = name,
            .mtime = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec,
        };
    }
    closedir(d);
    if (err) {
        bs_osfile_list_free(*entries, *count);
        *entries = NULL;
        *count = 0;
    }
    return err;
}

void bs_osfile_list_free(bs_osfile_entry *entries, size_t count)
{
    for (size_t i = 0; i < count; i++)
        free(entries[i].name);
    free(entries);
}

/* ---- Positional I/O ------------------------------------------------------------ */

struct bs_osfile_fd {
    int fd;
};

int bs_osfile_fd_open(const char *path, bool write, unsigned mode, bs_osfile_fd **out)
{
    *out = NULL;
    int fd = open(path, (write ? O_RDWR | O_CREAT : O_RDONLY) | O_CLOEXEC, (mode_t)mode);
    if (fd < 0)
        return errno;
    bs_osfile_fd *f = malloc(sizeof *f);
    if (!f)
        abort();
    f->fd = fd;
    *out = f;
    return 0;
}

void bs_osfile_fd_close(bs_osfile_fd *f)
{
    if (!f)
        return;
    close(f->fd);
    free(f);
}

int bs_osfile_pread(bs_osfile_fd *f, void *buf, size_t len, long long offset, size_t *got)
{
    *got = 0;
    while (*got < len) {
        ssize_t n = pread(f->fd, (char *)buf + *got, len - *got, (off_t)(offset + (long long)*got));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return errno;
        }
        if (n == 0)
            break;
        *got += (size_t)n;
    }
    return 0;
}

int bs_osfile_pwrite(bs_osfile_fd *f, const void *buf, size_t len, long long offset)
{
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(f->fd, (const char *)buf + done, len - done, (off_t)(offset + (long long)done));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return errno;
        }
        if (n == 0)
            return EIO;
        done += (size_t)n;
    }
    return 0;
}

int bs_osfile_fd_size(bs_osfile_fd *f, long long *size)
{
    struct stat st;
    if (fstat(f->fd, &st) != 0)
        return errno;
    *size = (long long)st.st_size;
    return 0;
}

int bs_osfile_fd_truncate(bs_osfile_fd *f, long long size)
{
    return ftruncate(f->fd, (off_t)size) == 0 ? 0 : errno;
}

int bs_osfile_fd_sync(bs_osfile_fd *f) { return fsync(f->fd) == 0 ? 0 : errno; }

int64_t bs_osfile_os_mtime_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

int64_t bs_osfile_os_mtime_per_s(void) { return 1000000000; }
