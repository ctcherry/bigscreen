/* The HDMI ELDs on Linux; see hdmi_eld.h. ALSA's HDA HDMI codecs show
 * each pin's ELD as /proc/asound/card<N>/eld#<codec>.<pin> (mode 0444). */
#include "ui/hdmi_eld.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

/* Reads a small /proc file whole (they have no size). */
static size_t read_small(const char *path, char *buf, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    size_t n = fread(buf, 1, size - 1, f);
    fclose(f);
    buf[n] = '\0';
    return n;
}

bool bs_hdmi_eld_describe(char *out, size_t size)
{
    size_t len = 0;
    if (size)
        out[0] = '\0';
    for (int card = 0; card < 8; card++) {
        char dir_path[64];
        snprintf(dir_path, sizeof dir_path, "/proc/asound/card%d", card);
        DIR *dir = opendir(dir_path);
        if (!dir)
            continue;
        struct dirent *e;
        while ((e = readdir(dir)) != NULL) {
            if (strncmp(e->d_name, "eld#", 4) != 0)
                continue;
            char path[384], text[4096], line[256];
            snprintf(path, sizeof path, "%s/%s", dir_path, e->d_name);
            if (!read_small(path, text, sizeof text) || !bs_hdmi_eld_summary(text, line, sizeof line))
                continue;
            int n = snprintf(out + len, size - len, "%scard%d %s: %s", len ? "; " : "", card, e->d_name, line);
            if (n > 0 && (size_t)n < size - len)
                len += (size_t)n;
        }
        closedir(dir);
    }
    return len > 0;
}
