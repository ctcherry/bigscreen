/* A replace's leftovers; see osfile.h. Shared, over the per-OS calls. */
#include "osfile/osfile.h"

#include <stdlib.h>
#include <string.h>

#include "osfile/osfile_os.h"

/* At least one digit, and only digits, from s up to end. */
static bool all_digits(const char *s, const char *end)
{
    if (s >= end)
        return false;
    for (; s < end; s++)
        if (*s < '0' || *s > '9')
            return false;
    return true;
}

bool bs_osfile_is_temp(const char *name)
{
    /* The last ".tmp-" in the name, then <pid>-<n> to the end. */
    const char *tag = NULL;
    for (const char *s = name; (s = strstr(s, ".tmp-")); s++)
        tag = s;
    if (!tag || tag == name)
        return false;
    const char *pid = tag + 5;
    const char *dash = strchr(pid, '-');
    return dash && all_digits(pid, dash) && all_digits(dash + 1, dash + 1 + strlen(dash + 1));
}

int bs_osfile_sweep_temps(const char *dir, int older_than_s, size_t *removed)
{
    *removed = 0;
    bs_osfile_entry *list = NULL;
    size_t count = 0;
    int err = bs_osfile_list_files(dir, &list, &count);
    if (err)
        return err;
    int64_t cutoff = bs_osfile_os_mtime_now() - (int64_t)older_than_s * bs_osfile_os_mtime_per_s();
    size_t dir_len = strlen(dir);
    for (size_t i = 0; i < count; i++) {
        if (!bs_osfile_is_temp(list[i].name) || list[i].mtime > cutoff)
            continue;
        size_t n = dir_len + strlen(list[i].name) + 2;
        char *path = malloc(n);
        if (!path)
            abort();
        memcpy(path, dir, dir_len);
        path[dir_len] = '/';
        memcpy(path + dir_len + 1, list[i].name, n - dir_len - 1);
        if (bs_osfile_remove(path) == 0)
            (*removed)++;
        free(path);
    }
    bs_osfile_list_free(list, count);
    return 0;
}
