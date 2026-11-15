/* This boot's id on Linux; see refresh_count.h. The kernel makes a new
 * random one at each boot; the Flatpak sandbox sees the host's. */
#include "platform/refresh_count.h"

#include <stdio.h>
#include <string.h>

bool bs_boot_id_read(char *out, size_t size)
{
    if (size)
        out[0] = '\0';
    FILE *f = fopen("/proc/sys/kernel/random/boot_id", "r");
    if (!f)
        return false;
    bool ok = size && fgets(out, (int)size, f) != NULL;
    fclose(f);
    if (!ok)
        return false;
    out[strcspn(out, " \t\r\n")] = '\0';
    return out[0] != '\0';
}
