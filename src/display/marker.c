/* The display-mode marker; see marker.h. */
#include "display/marker.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "osfile/osfile.h"

char *bs_display_marker_path(const char *cache_dir)
{
    size_t n = strlen(cache_dir) + 1 + sizeof BS_DISPLAY_MARKER_FILE;
    char *path = malloc(n);
    if (!path)
        abort();
    snprintf(path, n, "%s/%s", cache_dir, BS_DISPLAY_MARKER_FILE);
    return path;
}

char *bs_display_marker_format(const bs_display_marker *m)
{
    char buf[512], device[BS_DISPLAY_NAME_MAX + 8] = "", flags[32] = "";
    if (m->device[0])
        snprintf(device, sizeof device, "device=%s\n", m->device);
    if (m->hdr || m->wcg) {
        int k = 0;
        if (m->hdr)
            k += snprintf(flags + k, sizeof flags - (size_t)k, "hdr=%s\n", m->hdr == BS_DISPLAY_FLAG_ON ? "on" : "off");
        if (m->wcg)
            snprintf(flags + k, sizeof flags - (size_t)k, "wcg=%s\n", m->wcg == BS_DISPLAY_FLAG_ON ? "on" : "off");
    }
    int n = snprintf(buf, sizeof buf,
                     "# bigscreen: the display mode to put back (ADR 0006)\n"
                     "version=1\n"
                     "display=%s\n"
                     "%s"
                     "width=%d\n"
                     "height=%d\n"
                     "refresh_mhz=%d\n"
                     "%s",
                     m->display, device, (int)m->width, (int)m->height, (int)m->refresh_mhz, flags);
    char *out = malloc((size_t)n + 1);
    if (!out)
        abort();
    memcpy(out, buf, (size_t)n + 1);
    return out;
}

static bool parse_int(const char *s, int32_t *out)
{
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || end == s || *end || v < 0 || v > 1000000000L)
        return false;
    *out = (int32_t)v;
    return true;
}

int bs_display_marker_parse(const char *text, bs_display_marker *out)
{
    *out = (bs_display_marker){0};
    bool version = false, width = false, height = false, refresh = false, named = false;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[256];
        if (len >= sizeof line)
            return EINVAL;
        memcpy(line, p, len);
        line[len] = '\0';
        if (len && line[len - 1] == '\r')
            line[len - 1] = '\0';
        p = eol ? eol + 1 : p + len;
        if (!line[0] || line[0] == '#')
            continue;
        char *eq = strchr(line, '=');
        if (!eq)
            return EINVAL;
        *eq = '\0';
        const char *key = line, *value = eq + 1;
        if (strcmp(key, "version") == 0) {
            if (strcmp(value, "1") != 0)
                return EINVAL;
            version = true;
        } else if (strcmp(key, "display") == 0 || (strcmp(key, "output") == 0 && !named)) {
            /* `output` is the older spelling; `display` wins over it. */
            if (strlen(value) >= sizeof out->display)
                return EINVAL;
            snprintf(out->display, sizeof out->display, "%s", value);
            named = strcmp(key, "display") == 0;
        } else if (strcmp(key, "device") == 0) {
            if (strlen(value) >= sizeof out->device)
                return EINVAL;
            snprintf(out->device, sizeof out->device, "%s", value);
        } else if (strcmp(key, "width") == 0) {
            if (!(width = parse_int(value, &out->width)))
                return EINVAL;
        } else if (strcmp(key, "height") == 0) {
            if (!(height = parse_int(value, &out->height)))
                return EINVAL;
        } else if (strcmp(key, "refresh_mhz") == 0) {
            if (!(refresh = parse_int(value, &out->refresh_mhz)))
                return EINVAL;
        } else if (strcmp(key, "hdr") == 0 || strcmp(key, "wcg") == 0) {
            uint8_t v = strcmp(value, "on") == 0    ? BS_DISPLAY_FLAG_ON
                        : strcmp(value, "off") == 0 ? BS_DISPLAY_FLAG_OFF
                                                    : BS_DISPLAY_FLAG_KEEP; /* unreadable: leave it */
            if (key[0] == 'h')
                out->hdr = v;
            else
                out->wcg = v;
        }
    }
    if (!version || !width || !height || !refresh || out->width <= 0 || out->height <= 0 || out->refresh_mhz <= 0)
        return EINVAL;
    return 0;
}

int bs_display_marker_write(const char *path, const bs_display_marker *m)
{
    char *text = bs_display_marker_format(m);
    bs_osfile_replace r;
    int err = bs_osfile_replace_begin(&r, path, 0644);
    if (!err) {
        size_t len = strlen(text);
        errno = 0;
        if (fwrite(text, 1, len, r.file) != len) {
            err = errno ? errno : EIO;
            bs_osfile_replace_abort(&r);
        } else {
            err = bs_osfile_replace_commit(&r, true);
        }
    }
    free(text);
    return err;
}

int bs_display_marker_read(const char *path, bs_display_marker *out)
{
    FILE *f = bs_osfile_open_read(path);
    if (!f)
        return errno;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    int err = ferror(f) ? EIO : 0;
    bool more = !err && fgetc(f) != EOF;
    fclose(f);
    if (err)
        return err;
    if (more)
        return EINVAL; /* far bigger than a marker */
    buf[n] = '\0';
    return bs_display_marker_parse(buf, out);
}

int bs_display_marker_remove(const char *path)
{
    int err = bs_osfile_remove(path);
    return err == ENOENT ? 0 : err;
}
