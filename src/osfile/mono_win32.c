/* The monotonic clock on Windows; see mono.h. */
#include "osfile/mono.h"

#include <windows.h>

int64_t bs_mono_ns(void)
{
    static LONGLONG freq; /* fixed at boot; reading it twice is harmless */
    if (!freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    /* Split so the multiply can't overflow however long the PC has been up. */
    return now.QuadPart / freq * 1000000000 + now.QuadPart % freq * 1000000000 / freq;
}
