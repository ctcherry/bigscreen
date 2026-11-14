/* libFuzzer: the display-mode marker's text (bs_display_marker_parse); a
 * marker that parses must format and parse back to the same mode, and to
 * the same Display and device (ticket 186) unless the name ends in a
 * carriage return (a line's last '\r' is its CRLF ending; no OS names a
 * Display that way). */
#include "fuzz.h"

#include "display/marker.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *text = bs_fuzz_text(data, size);
    bs_display_marker m;
    if (bs_display_marker_parse(text, &m) == 0) {
        char *again = bs_display_marker_format(&m);
        bs_display_marker back;
        if (bs_display_marker_parse(again, &back) != 0 || back.width != m.width || back.height != m.height ||
            back.refresh_mhz != m.refresh_mhz)
            abort();
        size_t n = strlen(m.display);
        if ((n == 0 || m.display[n - 1] != '\r') && strcmp(back.display, m.display) != 0)
            abort();
        n = strlen(m.device);
        if ((n == 0 || m.device[n - 1] != '\r') && strcmp(back.device, m.device) != 0)
            abort();
        free(again);
    }
    free(text);
    return 0;
}
