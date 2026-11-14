/* The ELD file's line for the log; see hdmi_eld.h. */
#include "ui/hdmi_eld.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The value of `key` on one line "key<spaces or tabs>value", copied to
 * out without the line end; false when the line is another key. */
static bool value_of(const char *line, size_t len, const char *key, char *out, size_t size)
{
    size_t k = strlen(key);
    if (len <= k || strncmp(line, key, k) != 0 || (line[k] != ' ' && line[k] != '\t'))
        return false;
    size_t i = k;
    while (i < len && (line[i] == ' ' || line[i] == '\t'))
        i++;
    size_t n = len - i < size - 1 ? len - i : size - 1;
    memcpy(out, line + i, n);
    out[n] = '\0';
    return true;
}

bool bs_hdmi_eld_summary(const char *text, char *out, size_t size)
{
    if (size)
        out[0] = '\0';
    if (!text || size == 0)
        return false;
    bool valid = false;
    char name[96] = "", speakers[96] = "", v[96];
    int lpcm_channels = 0;
    bool lpcm[32] = {false};
    int channels[32] = {0};
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (value_of(line, len, "eld_valid", v, sizeof v))
            valid = atoi(v) == 1;
        else if (value_of(line, len, "monitor_name", v, sizeof v))
            snprintf(name, sizeof name, "%s", v);
        else if (value_of(line, len, "speakers", v, sizeof v))
            snprintf(speakers, sizeof speakers, "%s", v);
        else if (len > 3 && strncmp(line, "sad", 3) == 0 && line[3] >= '0' && line[3] <= '9') {
            /* sad<i>_coding_type "[0x1] LPCM", sad<i>_channels "8". The
             * digit first: strtol would skip white space, the line end too. */
            char *rest = NULL;
            long i = strtol(line + 3, &rest, 10);
            if (rest != line + 3 && i >= 0 && i < 32) {
                size_t off = (size_t)(rest - line);
                if (value_of(rest, len - off, "_coding_type", v, sizeof v))
                    lpcm[i] = strstr(v, "LPCM") != NULL;
                else if (value_of(rest, len - off, "_channels", v, sizeof v))
                    channels[i] = atoi(v);
            }
        }
        line = end ? end + 1 : line + len;
    }
    if (!valid)
        return false;
    for (int i = 0; i < 32; i++)
        if (lpcm[i] && channels[i] > lpcm_channels)
            lpcm_channels = channels[i];
    char pcm[32] = "no LPCM";
    if (lpcm_channels)
        snprintf(pcm, sizeof pcm, "LPCM up to %d ch", lpcm_channels);
    snprintf(out, size, "%s, speakers %s, %s", name[0] ? name : "(no name)", speakers[0] ? speakers : "?", pcm);
    return true;
}
