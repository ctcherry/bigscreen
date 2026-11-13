/* The Error page's text budget and the Season tabs' window; see page_layout.h. */
#include "ui/page_layout.h"

float bs_error_after(const bs_error_text_layout *L, float baseline, int lines)
{
    return baseline + (float)lines * L->line_h + L->gap;
}

bool bs_error_problem_fits(const bs_error_text_layout *L, float baseline, bool more_follow)
{
    float last = more_follow ? bs_error_after(L, baseline, L->max_lines) /* the "…and N more" line */
                             : baseline + (float)(L->max_lines - 1) * L->line_h;
    return last + L->descent <= L->bottom;
}

int bs_tab_window(int count, int anchor, int max, int margin, int lo)
{
    if (count <= max)
        return 0;
    int hi = count - max;
    if (anchor < 0)
        anchor = 0;
    bool low_ok = anchor >= lo + margin || lo == 0;
    bool high_ok = anchor < lo + max - margin || lo == hi;
    if (!(low_ok && high_ok && anchor >= lo && anchor < lo + max))
        lo = anchor - max / 2;
    return lo < 0 ? 0 : lo > hi ? hi : lo;
}
