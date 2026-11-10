/* The core test harness's OS calls on POSIX; see harness_os.h. */
#include "harness_os.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "core/util.h"
#include "platform/platform.h"

char *harness_os_temp_root(void)
{
    const char *tmp = getenv("TMPDIR");
    char *tmpl = bs_xasprintf("%s/bigscreen-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(tmpl)) {
        perror("mkdtemp");
        exit(99); /* Meson treats 99 as a hard error */
    }
    return tmpl;
}

static int remove_entry(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st;
    (void)flag;
    (void)ftw;
    return remove(path);
}

void harness_os_remove_tree(const char *root) { nftw(root, remove_entry, 16, FTW_DEPTH | FTW_PHYS); }

bool harness_os_set_mode(const char *path, unsigned mode) { return chmod(path, (mode_t)mode) == 0; }

bool harness_os_unix_modes(void) { return true; }

const bs_fs_port *harness_os_real_fs(void) { return bs_posix_fs(); }
