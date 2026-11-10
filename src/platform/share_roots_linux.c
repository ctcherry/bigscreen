/* `bigscreen paths` share roots on Linux: the Media Share is mounted under
 * /var/mnt (share_roots_os.h). */
#include "platform/share_roots_os.h"

void bs_share_roots_os_find(const char *const *hosts, size_t host_count, bs_share_roots *out)
{
    (void)hosts;
    (void)host_count;
    bs_share_roots_add(out, BS_SHARE_ROOT_FOLDER, "/var/mnt", NULL);
}

void bs_share_roots_os_given(const char *path, bs_share_roots *out)
{
    bs_share_roots_add(out, BS_SHARE_ROOT_FOLDER, path, NULL);
    out->items[out->count - 1].given = true;
}
