/* Keeping awake during playback on Linux; see keep_awake_os.h. SDL's
 * screensaver inhibit is the whole of it. */
#include "ui/keep_awake_os.h"

void bs_ui_keep_awake_os(bool on) {}
