/* No HDMI audio line on Windows; see hdmi_audio.h. Windows doesn't show
 * the sink's PCM or channel map to applications, and the refresh-switch
 * count is off there (no boot id). */
#include "ui/hdmi_audio.h"

const bs_hdmi_audio_reader *bs_hdmi_audio_os_reader(void) { return NULL; }
