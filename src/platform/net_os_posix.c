/* A socket error as words on POSIX: it is an errno value; see net_os.h. */
#include "platform/net_os.h"

#include <string.h>

const char *bs_net_os_strerror(long code, char buf[64])
{
    (void)buf;
    return strerror((int)code);
}
