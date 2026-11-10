/* Keeping awake during playback on Windows; see keep_awake_os.h. The same
 * call SDL3 makes (WIN_SuspendScreenSaver) with ES_SYSTEM_REQUIRED added;
 * SDL also swallows SC_SCREENSAVE and SC_MONITORPOWER while it inhibits.
 * Off: ES_CONTINUOUS alone clears both, as SDL_EnableScreenSaver does. */
#include "ui/keep_awake_os.h"

#include <windows.h>

#include "core/log.h"

void bs_ui_keep_awake_os(bool on)
{
    EXECUTION_STATE want = on ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED : ES_CONTINUOUS;
    if (!SetThreadExecutionState(want))
        BS_LOG_W("ui", "couldn't %s the display and system awake (SetThreadExecutionState)",
                 on ? "keep" : "stop keeping");
    else
        BS_LOG_D("ui", "display and system %s",
                 on ? "held awake (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)" : "free to sleep");
}
