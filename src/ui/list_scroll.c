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

float bs_list_scroll_target(const bs_tween *scroll, bs_list_focus where, int focus, int count, int rows, float row_h,
                            float shown_h, bool by_pointer)
{
    float at = (float)scroll->to; /* where the list is heading, not where it is mid-slide */
    switch (where) {
    case BS_LIST_FOCUS_ROW:
        return by_pointer ? bs_list_scroll_for_pointer(at, focus, count, rows, row_h, shown_h)
                          : bs_list_scroll_for_focus(at, focus, count, rows, row_h);
    case BS_LIST_FOCUS_ABOVE:
        return 0;
    case BS_LIST_FOCUS_ELSEWHERE:
        break;
    }
    return at;
}

/* ---- The track picker ---- */

float bs_picker_row_top(const bs_picker_layout *L, const bs_screen_model *m, int section, int item)
{
    float y = 0;
    for (int k = 0; k <= section && k < (int)m->overlay.section_count; k++) {
        const bs_model_section *s = &m->overlay.sections[k];
        if (s->title)
            y += L->heading_h;
        if (k == section)
            return y + (float)item * (L->row_h + L->row_gap);
        y += (float)s->item_count * (L->row_h + L->row_gap) + L->section_gap;
    }
    return y;
}

float bs_picker_list_height(const bs_picker_layout *L, const bs_screen_model *m)
{
    float y = 0;
    for (size_t k = 0; k < m->overlay.section_count; k++) {
        const bs_model_section *s = &m->overlay.sections[k];
        y += (s->title ? L->heading_h : 0) + (float)s->item_count * (L->row_h + L->row_gap) + L->section_gap;
    }
    return y - L->section_gap - L->row_gap;
}

double bs_picker_scroll_for(const bs_picker_layout *L, const bs_screen_model *m, double current)
{
    float window = L->window_h;
    float total = bs_picker_list_height(L, m);
    if (total <= window || m->overlay.focus.section < 0)
        return 0;
    float top = bs_picker_row_top(L, m, m->overlay.focus.section, m->overlay.focus.item);
    double s = current;
    if (top - s < 0)
        s = top - (m->overlay.focus.item == 0 ? L->heading_h : 0);
    if (top + L->row_h - s > window)
        s = top + L->row_h - window;
    if (s < 0)
        s = 0;
    if (s > total - window)
        s = total - window;
    return s;
}

double bs_picker_scroll_target(const bs_picker_layout *L, const bs_screen_model *m, const bs_tween *scroll)
{
    return bs_picker_scroll_for(L, m, scroll->to);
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
