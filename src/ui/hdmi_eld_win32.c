/* The HDMI ELDs on Windows; see hdmi_eld.h. Windows doesn't show them to
 * applications, so the log line has the AO's layout alone. */
#include "ui/hdmi_eld.h"

bool bs_hdmi_eld_describe(char *out, size_t size)
{
    if (size)
        out[0] = '\0';
    return false;
}
