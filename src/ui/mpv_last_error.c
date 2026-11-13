/* The end-file's detail; see mpv_last_error.h. */
#include "ui/mpv_last_error.h"

#include <stdio.h>

void bs_mpv_last_error_reset(bs_mpv_last_error *le) { *le = (bs_mpv_last_error){0}; }

void bs_mpv_last_error_feed(bs_mpv_last_error *le, bs_mpv_line_level level, const char *prefix, const char *text,
                            size_t n, int64_t now_ns)
{
    if (!n || level == BS_MPV_LINE_OTHER)
        return;
    bs_mpv_last_line *line = level == BS_MPV_LINE_ERROR ? &le->error : &le->warning;
    snprintf(line->text, sizeof line->text, "[%s] %.*s", prefix, (int)n, text);
    line->at_ns = now_ns;
}

const char *bs_mpv_last_error_detail(const bs_mpv_last_error *le, int64_t now_ns)
{
    if (!le->error.text[0] || now_ns - le->error.at_ns > BS_MPV_LAST_ERROR_WINDOW_NS)
        return NULL;
    return le->error.text;
}

const char *bs_mpv_last_error_warning(const bs_mpv_last_error *le)
{
    return le->warning.text[0] ? le->warning.text : NULL;
}
