/* Log sink: stderr plus bigscreen.log in the state folder
 * ($XDG_STATE_HOME/bigscreen, %LOCALAPPDATA%\bigscreen). The line's
 * spelling is osfile's (bs_osfile_log_write), shared with the instance
 * layer's lines. */
#include "platform/platform.h"

#include <errno.h>
#include <stdlib.h>

#include "osfile/osfile.h"

static void sink_fn(void *self, bs_log_level level, const char *module, const char *message)
{
    bs_log_file_sink *sink = self;
    char stamp[BS_OSFILE_LOG_STAMP_MAX];
    bs_osfile_log_stamp(stamp);
    bs_osfile_log_write(stderr, stamp, bs_log_level_name(level), module, message);
    if (sink->file)
        bs_osfile_log_write(sink->file, stamp, bs_log_level_name(level), module, message);
}

void bs_log_file_sink_install(bs_log_file_sink *sink) { bs_log_set_sink(sink_fn, sink); }

int bs_log_file_sink_open(bs_log_file_sink *sink, const char *path)
{
    bs_log_file_sink_close(sink);
    /* One generation: a log grown past the limit becomes <path>.1 (any
     * older .1 goes), so it never grows without bound. Best effort: if the
     * rename fails, this run appends to the big one. */
    long long size = 0;
    if (bs_osfile_size(path, &size) == 0 && size > BS_LOG_ROTATE_BYTES) {
        char *old = bs_xasprintf("%s.1", path);
        bs_osfile_rename(path, old);
        free(old);
    }
    /* 0600: the log names the Media Share's paths and the Household's
     * titles; private on its own, not only by its folder's mode. */
    sink->file = bs_osfile_open_append(path, 0600);
    return sink->file ? 0 : errno;
}

void bs_log_file_sink_close(bs_log_file_sink *sink)
{
    if (sink->file)
        fclose(sink->file);
    sink->file = NULL;
}
