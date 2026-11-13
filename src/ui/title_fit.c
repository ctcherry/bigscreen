#include "ui/title_fit.h"

float bs_title_fit_step(float full, float two, int k)
{
    return two + (full - two) * (float)k / (float)BS_TITLE_FIT_STEPS;
}

bs_title_fit bs_title_fit_for(float w, float full, float two, float tw)
{
    if (tw <= w)
        return (bs_title_fit){full, 1};
    if (two > full)
        two = full;
    /* Width grows with the size: at size s the title is tw * s / full. */
    float one = full * w / tw * BS_TITLE_FIT_MARGIN; /* the largest size that fits on one line */
    for (int k = BS_TITLE_FIT_STEPS - 1; k >= 0; k--) {
        float s = bs_title_fit_step(full, two, k);
        if (s <= one)
            return (bs_title_fit){s, 1};
    }
    return (bs_title_fit){two, 2};
}
