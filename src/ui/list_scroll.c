/* The painters' plain lists' scroll rules; see list_scroll.h. */
#include "ui/list_scroll.h"

static float list_max(int count, int rows, float row_h) { return count > rows ? (float)(count - rows) * row_h : 0; }

float bs_list_scroll_for_focus(float current, int focus, int count, int rows, float row_h)
{
    float max = list_max(count, rows, row_h);
    int first = (int)(current / row_h + 0.5f);
    if (focus < first + 1)
        first = focus - 1;
    if (focus > first + rows - 2)
        first = focus - rows + 2;
    float s = (float)first * row_h;
    return s < 0 ? 0 : s > max ? max : s;
}

float bs_list_scroll_for_pointer(float current, int focus, int count, int rows, float row_h, float shown_h)
{
    float s = current;
    if (focus >= 0) {
        float top = (float)focus * row_h;
        /* A thousandth of slack, so a scroll this computed keeps its row. */
        if (top < s - 1e-3f)
            s = top;
        else if (top + row_h > s + shown_h + 1e-3f)
            s = top + row_h - shown_h;
    }
    float max = list_max(count, rows, row_h);
    return s < 0 ? 0 : s > max ? max : s;
}

int bs_list_kept_focus(int kept, int focus, int count)
{
    int k = focus >= 0 && focus < count ? focus : kept;
    if (k >= count)
        k = count - 1;
    return k < 0 ? 0 : k;
}

int bs_list_first_for_focus(int focus, int visible) { return focus >= visible ? focus - visible + 1 : 0; }

int bs_list_first_for_pointer(int first, int focus, int count, int visible)
{
    if (focus >= 0 && focus < first)
        first = focus;
    else if (focus >= first + visible)
        first = focus - visible + 1;
    int max = count > visible ? count - visible : 0;
    return first < 0 ? 0 : first > max ? max : first;
}
