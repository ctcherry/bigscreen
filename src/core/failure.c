/* Playback failure reasons; see failure.h. */
#include "core/failure.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"

bs_failure bs_failure_from_errno(int err, bool share_reachable)
{
    if (!err)
        return BS_FAILURE_NONE;
    if (!share_reachable)
        return BS_FAILURE_SHARE_UNAVAILABLE;
    switch (err) {
    case ENOENT:
    case ENOTDIR:
        return BS_FAILURE_NOT_FOUND;
    case EACCES:
    case EPERM:
        return BS_FAILURE_PERMISSION;
    default:
        return BS_FAILURE_READ_ERROR;
    }
}

/* Case-insensitive substring. */
static bool has(const char *text, const char *needle)
{
    if (!text)
        return false;
    size_t n = strlen(needle);
    for (const char *s = text; *s; s++) {
        size_t i = 0;
        while (i < n && s[i] && tolower((unsigned char)s[i]) == tolower((unsigned char)needle[i]))
            i++;
        if (i == n)
            return true;
    }
    return false;
}

static bool has_any(const char *text, const char *const *needles)
{
    for (; *needles; needles++)
        if (has(text, *needles))
            return true;
    return false;
}

/* "... codec 'av1' ..." -> "av1". */
static char *quoted_codec(const char *text)
{
    const char *at = text ? strstr(text, "codec '") : NULL;
    if (!at)
        return NULL;
    at += strlen("codec '");
    const char *end = strchr(at, '\'');
    return end && end > at ? bs_xstrndup(at, (size_t)(end - at)) : NULL;
}

/* What mpv logs for each, most specific first (checked against the last
 * error mpv logged for the file, then against its end-file error).
 * Damaged's needles are phrases, not lone words: "packet" and "broken"
 * alone also match lines a healthy file logs ("Too many packets in the
 * demuxer packet queues", "Discarding potentially broken or useless
 * index"). */
static const char *const not_found[] = {"no such file", NULL};
static const char *const permission[] = {"permission denied", "operation not permitted", NULL};
static const char *const read_error[] = {"input/output error", "read error", "i/o error", NULL};
static const char *const cant_decode[] = {"failed to initialize a decoder", "could not open codec", "no decoder",
                                          "unsupported codec", "decoder not found", NULL};
static const char *const not_video[] = {"failed to recognize file format", "unrecognized file format",
                                        "no audio or video", "no video or audio", NULL};
static const char *const damaged[] = {"invalid data", "corrupt", "damaged", "incomplete file", "truncated",
                                      "beyond end of file", "ebml", "invalid nal", "error while decoding",
                                      "parsing failed", "broken frame", "broken file", "invalid packet",
                                      "bad packet", NULL};

static bs_failure classify(const char *text, char **codec)
{
    if (has_any(text, not_found))
        return BS_FAILURE_NOT_FOUND;
    if (has_any(text, permission))
        return BS_FAILURE_PERMISSION;
    if (has_any(text, read_error))
        return BS_FAILURE_READ_ERROR;
    if (has_any(text, cant_decode)) {
        *codec = quoted_codec(text);
        return BS_FAILURE_CANT_DECODE;
    }
    if (has_any(text, not_video))
        return BS_FAILURE_NOT_VIDEO;
    if (has_any(text, damaged))
        return BS_FAILURE_DAMAGED;
    return BS_FAILURE_UNKNOWN;
}

bs_failure bs_failure_from_player(const char *error, const char *detail, char **codec)
{
    *codec = NULL;
    bs_failure r = classify(detail, codec);
    if (r == BS_FAILURE_UNKNOWN)
        r = classify(error, codec);
    return r;
}

char *bs_failure_sentence(bs_failure reason, const char *arg, const char *source)
{
    switch (reason) {
    case BS_FAILURE_NONE:
        return bs_xstrdup("");
    case BS_FAILURE_SHARE_UNAVAILABLE:
        return bs_xasprintf("The Media Share isn't available at %s.", arg && *arg ? arg : "its folder");
    case BS_FAILURE_NOT_FOUND:
        return bs_xasprintf("This file isn't on the Media Share. Check the path mapping or %s.",
                            source ? source : "Radarr");
    case BS_FAILURE_PERMISSION:
        return bs_xstrdup("bigscreen isn't allowed to read this file. Check its permissions on the NAS.");
    case BS_FAILURE_READ_ERROR:
        return bs_xstrdup("The Media Share couldn't read this file.");
    case BS_FAILURE_NOT_VIDEO:
        return bs_xstrdup("This doesn't look like a video file.");
    case BS_FAILURE_CANT_DECODE:
        return arg && *arg ? bs_xasprintf("bigscreen can't play this file's video format (%s).", arg)
                           : bs_xstrdup("bigscreen can't play this file's video format.");
    case BS_FAILURE_DAMAGED:
        return bs_xstrdup("This file looks damaged.");
    case BS_FAILURE_UNKNOWN:
        break;
    }
    return bs_xstrdup("Couldn't play this file.");
}

static const char *const ids[] = {
    [BS_FAILURE_NONE] = "",
    [BS_FAILURE_SHARE_UNAVAILABLE] = "share_unavailable",
    [BS_FAILURE_NOT_FOUND] = "not_found",
    [BS_FAILURE_PERMISSION] = "permission_denied",
    [BS_FAILURE_READ_ERROR] = "read_error",
    [BS_FAILURE_NOT_VIDEO] = "not_video",
    [BS_FAILURE_CANT_DECODE] = "cant_decode",
    [BS_FAILURE_DAMAGED] = "damaged",
    [BS_FAILURE_UNKNOWN] = "unknown",
};

const char *bs_failure_id(bs_failure reason) { return ids[reason]; }

bs_failure bs_failure_from_id(const char *id)
{
    for (size_t i = 1; id && i < sizeof ids / sizeof ids[0]; i++)
        if (strcmp(ids[i], id) == 0)
            return (bs_failure)i;
    return BS_FAILURE_NONE;
}

/* Unplayable is "failed to play ... for a known reason" (GLOSSARY): every
 * file-caused reason at start marks, but Unknown doesn't (it may not be
 * the file at all), and nor does a whole-share outage. */
bool bs_failure_marks_at_start(bs_failure reason)
{
    return reason != BS_FAILURE_NONE && reason != BS_FAILURE_SHARE_UNAVAILABLE && reason != BS_FAILURE_UNKNOWN;
}

bool bs_failure_marks_mid_play(bs_failure reason)
{
    return reason == BS_FAILURE_DAMAGED || reason == BS_FAILURE_CANT_DECODE;
}
