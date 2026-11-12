/* Keeping awake on Windows; see keep_awake_os.h. The same call SDL3 makes
 * (WIN_SuspendScreenSaver) with ES_SYSTEM_REQUIRED added; SDL also
 * swallows SC_SCREENSAVE and SC_MONITORPOWER while it inhibits. Nothing
 * held: ES_CONTINUOUS alone clears both, as SDL_EnableScreenSaver does. */
#include "ui/keep_awake_os.h"

#include <windows.h>

#include "core/log.h"

void bs_ui_keep_awake_os(bs_keep_awake k)
{
    EXECUTION_STATE want = ES_CONTINUOUS | (k.system ? ES_SYSTEM_REQUIRED : 0) | (k.display ? ES_DISPLAY_REQUIRED : 0);
    if (!SetThreadExecutionState(want))
        BS_LOG_W("ui", "couldn't set what is kept awake (SetThreadExecutionState 0x%lx)", (unsigned long)want);
    else
        BS_LOG_D("ui", "kept awake: %s", k.display && k.system ? "display and system (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)"
                                         : k.system           ? "the system, the display free to go off (ES_SYSTEM_REQUIRED)"
                                         : k.display          ? "the display (ES_DISPLAY_REQUIRED)"
                                                              : "nothing, free to sleep");
}
