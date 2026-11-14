/* Picking a mode for a rate; see mode_pick.h. */
#include "display/mode_pick.h"

int bs_display_modes_pick(const bs_display_os_mode *modes, size_t count, const bs_display_os_mode *want)
{
    int best = -1;
    int64_t best_diff = 0;
    for (size_t i = 0; i < count; i++) {
        const bs_display_os_mode *m = &modes[i];
        if (m->width != want->width || m->height != want->height || m->refresh_mhz <= 0)
            continue;
        int64_t diff = (int64_t)m->refresh_mhz - want->refresh_mhz;
        if (diff < 0)
            diff = -diff;
        if (diff * 200 > (int64_t)want->refresh_mhz) /* more than 0.5% off */
            continue;
        /* A progressive mode beats an interlaced one at any distance;
         * among modes of one kind, the nearest (then the preferred). */
        bool best_interlaced = best >= 0 && modes[best].interlaced;
        if (best < 0 || (best_interlaced && !m->interlaced) ||
            (best_interlaced == m->interlaced &&
             (diff < best_diff || (diff == best_diff && m->preferred && !modes[best].preferred)))) {
            best = (int)i;
            best_diff = diff;
        }
    }
    return best;
}
