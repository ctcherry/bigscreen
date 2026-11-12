/* The art store's files: today's one file per variant (art_store_backend.h). */
#include "platform/art_store_backend.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include "core/util.h"
#include "osfile/osfile.h"
#include "platform/art_codec.h"
#include "platform/art_io.h"

int bs_art_files_get(const char *art_dir, const char *key, bs_art_variant v, unsigned char **data, size_t *len,
                     uint64_t *ns)
{
    *data = NULL;
    *len = 0;
    char *path = bs_art_key_path(art_dir, key, v);
    /* As art_codec's load did before the seam: each step timed when asked. */
    uint64_t t0 = ns ? bs_art_io_now() : 0;
    FILE *f = bs_osfile_open_read(path);
    int err = f ? 0 : errno;
    uint64_t t1 = ns ? bs_art_io_now() : 0;
    if (ns)
        ns[BS_ART_IO_OPEN] += t1 - t0;
    free(path);
    if (!f)
        return err ? err : ENOENT;
    unsigned char *buf = NULL;
    size_t n = 0, cap = 0;
    for (;;) {
        if (n == cap) {
            cap = cap ? cap * 2 : 256 * 1024;
            buf = bs_xrealloc(buf, cap);
        }
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0)
            break;
    }
    bool read_ok = !ferror(f);
    uint64_t t2 = ns ? bs_art_io_now() : 0;
    fclose(f);
    if (ns) {
        ns[BS_ART_IO_READ] += t2 - t1;
        ns[BS_ART_IO_CLOSE] += bs_art_io_now() - t2;
    }
    if (!read_ok) {
        free(buf);
        return EIO;
    }
    *data = buf;
    *len = n;
    return 0;
}

int bs_art_files_size(const char *art_dir, const char *key, bs_art_variant v, long long *size)
{
    char *path = bs_art_key_path(art_dir, key, v);
    int err = bs_osfile_size(path, size);
    free(path);
    return err;
}

bool bs_art_files_put(const char *art_dir, const char *key, bs_art_variant v, const unsigned char *data, size_t len,
                      char **error)
{
    char *path = bs_art_key_path(art_dir, key, v);
    bool ok = bs_image_write_bytes(path, data, len, error);
    free(path);
    return ok;
}

int bs_art_files_remove(const char *art_dir, const char *key, bs_art_variant v)
{
    char *path = bs_art_key_path(art_dir, key, v);
    int err = bs_osfile_remove(path);
    free(path);
    return err;
}
