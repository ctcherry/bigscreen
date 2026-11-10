/* Platform file I/O on POSIX; see osfile.h. */
#include "osfile/osfile.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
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

FILE *bs_osfile_open_append(const char *path)
{
    return open_stream(path, O_WRONLY | O_CREAT | O_APPEND, 0666, "ab");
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
