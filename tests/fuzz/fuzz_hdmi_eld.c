/* libFuzzer: an ALSA eld# file's text to its log line (bs_hdmi_eld_summary,
 * the pure part of src/ui/hdmi_eld.c), into a roomy and a tiny buffer. */
#include "fuzz.h"

#include "ui/hdmi_eld.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *text = bs_fuzz_text(data, size);
    char line[256], tiny[8];
    bool ok = bs_hdmi_eld_summary(text, line, sizeof line);
    if (strlen(line) >= sizeof line || (!ok && line[0]))
        abort();
    (void)bs_hdmi_eld_summary(text, tiny, sizeof tiny);
    if (strlen(tiny) >= sizeof tiny)
        abort();
    free(text);
    return 0;
}
