/* Log sink: stderr plus bigscreen.log in the state folder
 * ($XDG_STATE_HOME/bigscreen, %LOCALAPPDATA%\bigscreen). */
#include "platform/platform.h"

#include <errno.h>
#include <time.h>

#include "compat.h"
#include "osfile/osfile.h"

/* Flushed per line, so the file has each line as it is logged, on every
 * OS, however the stream is buffered (log lines are rare). */
static void write_line(FILE *out, const char *stamp, bs_log_level level, const char *module, const char *message)
{
    fprintf(out, "%s %-5s %s: %s\n", stamp, bs_log_level_name(level), module, message);
    fflush(out);
}

static void sink_fn(void *self, bs_log_level level, const char *module, const char *message)
{
    bs_log_file_sink *sink = self;
    char stamp[32];
    struct timespec ts;
    if (!timespec_get(&ts, TIME_UTC))
        ts = (struct timespec){.tv_sec = time(NULL)};
    time_t now = ts.tv_sec;
    struct tm tm;
    bs_localtime_r(&now, &tm);
    /* Local time to the millisecond: 2026-11-10T01:24:25.123 */
    size_t n = strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S", &tm);
    snprintf(stamp + n, sizeof stamp - n, ".%03ld", ts.tv_nsec / 1000000);
    write_line(stderr, stamp, level, module, message);
    if (sink->file)
        write_line(sink->file, stamp, level, module, message);
}

void bs_log_file_sink_install(bs_log_file_sink *sink) { bs_log_set_sink(sink_fn, sink); }

int bs_log_file_sink_open(bs_log_file_sink *sink, const char *path)
{
    bs_log_file_sink_close(sink);
    sink->file = bs_osfile_open_append(path);
    return sink->file ? 0 : errno;
}

void bs_log_file_sink_close(bs_log_file_sink *sink)
{
    if (sink->file)
        fclose(sink->file);
    sink->file = NULL;
}
