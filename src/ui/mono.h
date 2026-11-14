/* The loop's clock in fractional ms: the one monotonic clock
 * (osfile/mono.h), the same clock and origin as the host's Clock port, so
 * core deadlines and tween times compare directly (XC-14). */
#ifndef BS_UI_MONO_H
#define BS_UI_MONO_H

#include "osfile/mono.h"

static inline double bs_mono_ms(void) { return (double)bs_mono_ns() / 1e6; }

#endif
