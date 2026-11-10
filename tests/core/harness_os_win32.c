/*
 * The core test harness's OS calls on Windows; see harness_os.h.
 *
 * Until ticket 05 brings the real Win32 fs port (fs_win32.c), the fake fs
 * wraps a small stand-in here, over the UCRT's low-level file calls. Test
 * paths are the harness's own temp tree, so narrow paths are enough. When
 * fs_win32.c lands, harness_os_real_fs returns it and the stand-in goes.
 */
#include "harness_os.h"

#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <windows.h>

#include "core/util.h"

#define MAX_SMALL_FILE (4 * 1024 * 1024)

/* ---- Temp tree ------------------------------------------------------------- */

static unsigned temp_counter;

char *harness_os_temp_root(void)
{
    char base[MAX_PATH + 1];
    DWORD n = GetTempPathA(sizeof base, base);
    if (n == 0 || n > MAX_PATH) {
        fprintf(stderr, "GetTempPathA failed\n");
        exit(99); /* Meson treats 99 as a hard error */
    }
    for (char *p = base; *p; p++)
        if (*p == '\\')
            *p = '/';
    /* Until the core has the Windows path style (ticket 02), it only takes
     * paths that start with '/' as absolute. So the tree is named without
     * its drive ("/users/.../Temp/..."), and that drive is made current so
     * Windows resolves the name there. Ticket 02 drops this: config then
     * rejects rootless paths, and the drive stays in. */
    const char *rooted = base;
    if (base[0] && base[1] == ':' && base[2] == '/') {
        char drive[4] = {base[0], ':', '\\', '\0'};
        if (!SetCurrentDirectoryA(drive)) {
            fprintf(stderr, "SetCurrentDirectoryA %s failed\n", drive);
            exit(99);
        }
        rooted = base + 2;
    }
    for (int attempt = 0; attempt < 100; attempt++) {
        char *root = bs_xasprintf("%sbigscreen-test-%lu-%u", rooted, (unsigned long)GetCurrentProcessId(),
                                  temp_counter++);
        if (_mkdir(root) == 0)
            return root;
        int err = errno;
        free(root);
        if (err != EEXIST)
            break;
    }
    perror("temp root");
    exit(99);
}

void harness_os_remove_tree(const char *root)
{
    char *pattern = bs_path_join(BS_PATH_POSIX, root, "*");
    struct __finddata64_t e;
    intptr_t h = _findfirst64(pattern, &e);
    free(pattern);
    if (h != -1) {
        do {
            if (strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0)
                continue;
            char *path = bs_path_join(BS_PATH_POSIX, root, e.name);
            if (e.attrib & _A_SUBDIR)
                harness_os_remove_tree(path);
            else
                remove(path);
            free(path);
        } while (_findnext64(h, &e) == 0);
        _findclose(h);
    }
    _rmdir(root);
}

/* Windows files have no group/other bits: the stand-in fs reports owner-only
 * modes, and the permission tests wait for the DACL check (ticket 06). */
bool harness_os_set_mode(const char *path, unsigned mode)
{
    (void)path;
    (void)mode;
    return true;
}

bool harness_os_unix_modes(void) { return false; }

/* ---- Stand-in fs port -------------------------------------------------------- */

static int fs_stat(void *self, const char *path, bs_fs_stat *out)
{
    struct _stat64 st;
    if (_stat64(path, &st) != 0)
        return errno;
    *out = (bs_fs_stat){
        .is_dir = (st.st_mode & _S_IFMT) == _S_IFDIR,
        .size = (int64_t)st.st_size,
        .mode = (unsigned)(st.st_mode & 0700),
    };
    return 0;
}

static int fs_read_file(void *self, const char *path, char **data, size_t *len)
{
    int fd = _open(path, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (fd < 0)
        return errno;
    size_t cap = 4096, used = 0;
    char *buf = bs_xmalloc(cap + 1);
    for (;;) {
        if (used == cap) {
            if (cap >= MAX_SMALL_FILE) {
                free(buf);
                _close(fd);
                return EFBIG;
            }
            cap *= 2;
            buf = bs_xrealloc(buf, cap + 1);
        }
        int n = _read(fd, buf + used, (unsigned)(cap - used));
        if (n < 0) {
            int err = errno;
            free(buf);
            _close(fd);
            return err;
        }
        if (n == 0)
            break;
        used += (size_t)n;
    }
    _close(fd);
    buf[used] = '\0';
    *data = buf;
    *len = used;
    return 0;
}

static int fs_create_file(void *self, const char *path, const char *data, size_t len, unsigned mode)
{
    int fd = _open(path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
    if (fd < 0)
        return errno;
    int err = 0;
    while (len && !err) {
        int n = _write(fd, data, (unsigned)len);
        if (n < 0) {
            err = errno;
            break;
        }
        data += n;
        len -= (size_t)n;
    }
    if (_close(fd) != 0 && !err)
        err = errno;
    if (err)
        remove(path);
    return err;
}

static bool is_sep(char c) { return c == '/' || c == '\\'; }

static int fs_make_dirs(void *self, const char *path, unsigned mode)
{
    char *p = bs_xstrdup(path);
    int err = 0;
    /* Skip a drive ("C:/") so the first mkdir is a real folder. */
    char *q = p + 1;
    if (p[0] && p[1] == ':')
        q = is_sep(p[2]) ? p + 3 : p + 2;
    for (;; q++) {
        if (!is_sep(*q) && *q != '\0')
            continue;
        char saved = *q;
        *q = '\0';
        if (*p && _mkdir(p) != 0 && errno != EEXIST) {
            err = errno;
            break;
        }
        *q = saved;
        if (!saved)
            break;
    }
    if (!err) {
        struct _stat64 st;
        if (_stat64(p, &st) != 0)
            err = errno;
        else if ((st.st_mode & _S_IFMT) != _S_IFDIR)
            err = ENOTDIR;
    }
    free(p);
    return err;
}

static int fs_probe_writable_dir(void *self, const char *path)
{
    static unsigned counter;
    for (int attempt = 0; attempt < 100; attempt++) {
        char *name = bs_xasprintf(".bigscreen-write-test-%lu-%u", (unsigned long)GetCurrentProcessId(), counter++);
        char *probe = bs_path_join(BS_PATH_POSIX, path, name);
        free(name);
        int fd = _open(probe, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
        int err = fd < 0 ? errno : 0;
        if (fd >= 0) {
            _close(fd);
            remove(probe);
        }
        free(probe);
        if (err != EEXIST)
            return err;
    }
    return EEXIST;
}

static int fs_probe_readable(void *self, const char *path)
{
    int fd = _open(path, _O_RDONLY | _O_BINARY | _O_NOINHERIT);
    if (fd < 0)
        return errno;
    char buf[4096];
    int err = _read(fd, buf, sizeof buf) < 0 ? errno : 0;
    _close(fd);
    return err;
}

static int fs_list_subdirs(void *self, const char *path, char ***names, size_t *count)
{
    *names = NULL;
    *count = 0;
    struct _stat64 st;
    if (_stat64(path, &st) != 0)
        return errno;
    if ((st.st_mode & _S_IFMT) != _S_IFDIR)
        return ENOTDIR;
    char *pattern = bs_path_join(BS_PATH_POSIX, path, "*");
    struct __finddata64_t e;
    intptr_t h = _findfirst64(pattern, &e);
    free(pattern);
    if (h == -1)
        return errno == ENOENT ? 0 : errno;
    size_t cap = 0;
    do {
        if (!(e.attrib & _A_SUBDIR) || strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0)
            continue;
        if (*count == cap) {
            cap = cap ? cap * 2 : 16;
            *names = bs_xrealloc(*names, cap * sizeof **names);
        }
        (*names)[(*count)++] = bs_xstrdup(e.name);
    } while (_findnext64(h, &e) == 0);
    _findclose(h);
    return 0;
}

static const bs_fs_port standin_fs = {
    .self = NULL,
    .stat = fs_stat,
    .read_file = fs_read_file,
    .create_file = fs_create_file,
    .make_dirs = fs_make_dirs,
    .probe_writable_dir = fs_probe_writable_dir,
    .probe_readable = fs_probe_readable,
    .list_subdirs = fs_list_subdirs,
    /* fake_fs answers probes itself, through probe_readable. */
    .probe_start = NULL,
};

const bs_fs_port *harness_os_real_fs(void) { return &standin_fs; }
