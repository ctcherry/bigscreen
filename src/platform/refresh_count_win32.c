/* No boot id on Windows; see refresh_count.h. The counter is off there:
 * no file, and nothing in the log. */
#include "platform/refresh_count.h"

bool bs_boot_id_read(char *out, size_t size)
{
    if (size)
        out[0] = '\0';
    return false;
}
