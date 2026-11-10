/*
 * Where shipped data sits on Linux: <prefix>/share/bigscreen beside
 * <prefix>/bin, found through /proc/self/exe, and the datadir compiled in
 * at install time (BS_DATADIR, from Meson).
 */
#include "platform/platform.h"

#include <stdlib.h>
#include <unistd.h>

#include "core/util.h"

char *bs_data_root_next_to_binary(void)
{
    char exe[4096];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (len <= 0)
        return NULL;
    exe[len] = '\0';
    char *bin = bs_path_dirname(BS_PATH_POSIX, exe);
    char *root = bs_xasprintf("%s/../share/bigscreen", bin);
    free(bin);
    return root;
}

const char *bs_data_root_installed(void) { return BS_DATADIR; }
