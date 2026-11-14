/* The log's line, written once for every writer; see osfile.h. Shared by
 * every OS (localtime_r's spelling is compat.h's). */
#include "osfile/osfile.h"

#include <time.h>

#include "compat.h"

void bs_osfile_log_stamp(char stamp[BS_OSFILE_LOG_STAMP_MAX])
{
    struct timespec ts;
    if (!timespec_get(&ts, TIME_UTC))
        ts = (struct timespec){.tv_sec = time(NULL)};
    time_t now = ts.tv_sec;
    struct tm tm;
    if (!bs_localtime_r(&now, &tm)) {
        snprintf(stamp, BS_OSFILE_LOG_STAMP_MAX, "-");
        return;
    }
    size_t n = strftime(stamp, BS_OSFILE_LOG_STAMP_MAX, "%Y-%m-%dT%H:%M:%S", &tm);
    snprintf(stamp + n, BS_OSFILE_LOG_STAMP_MAX - n, ".%03ld", ts.tv_nsec / 1000000);
}

void bs_osfile_log_write(FILE *out, const char *stamp, const char *level, const char *module, const char *message)
{
    fprintf(out, "%s %-5s %s: %s\n", stamp, level, module, message);
    fflush(out);
}
