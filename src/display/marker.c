/* The display-mode marker; see marker.h. */
#include "display/marker.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
    char buf[512];
    int n = snprintf(buf, sizeof buf,
                     "# bigscreen: the display mode to put back (ADR 0006)\n"
                     "version=1\n"
                     "display=%s\n"
                     "width=%d\n"
                     "height=%d\n"
                     "refresh_mhz=%d\n",
                     m->display, (int)m->width, (int)m->height, (int)m->refresh_mhz);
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
        } else if (strcmp(key, "width") == 0) {
            if (!(width = parse_int(value, &out->width)))
                return EINVAL;
        } else if (strcmp(key, "height") == 0) {
            if (!(height = parse_int(value, &out->height)))
                return EINVAL;
        } else if (strcmp(key, "refresh_mhz") == 0) {
            if (!(refresh = parse_int(value, &out->refresh_mhz)))
                return EINVAL;
        }
    }
    if (!version || !width || !height || !refresh || out->width <= 0 || out->height <= 0 || out->refresh_mhz <= 0)
        return EINVAL;
    return 0;
}

int bs_display_marker_write(const char *path, const bs_display_marker *m)
{
    size_t n = strlen(path) + 8;
    char *tmp = malloc(n);
    if (!tmp)
        abort();
    snprintf(tmp, n, "%s.tmp", path);
    char *text = bs_display_marker_format(m);
    int err = 0;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        err = errno;
        goto out;
    }
    size_t len = strlen(text), done = 0;
    while (done < len) {
        ssize_t w = write(fd, text + done, len - done);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0) {
            err = w < 0 ? errno : EIO;
            break;
        }
        done += (size_t)w;
    }
    if (!err && fsync(fd) != 0)
        err = errno;
    if (close(fd) != 0 && !err)
        err = errno;
    if (!err && rename(tmp, path) != 0)
        err = errno;
    if (err)
        unlink(tmp);
out:
    free(text);
    free(tmp);
    return err;
}

int bs_display_marker_read(const char *path, bs_display_marker *out)
{
    FILE *f = fopen(path, "re");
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
    if (unlink(path) == 0 || errno == ENOENT)
        return 0;
    return errno;
}
