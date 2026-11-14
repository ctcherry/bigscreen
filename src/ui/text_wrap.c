/* Line breaking; see text_wrap.h. The rules are bs_text_draw_wrapped's
 * from before O8, measured instead of shaped. */
#include "ui/text_wrap.h"

/* Where words break. A line feed, carriage return or tab in catalog text
 * (Sonarr's overviews have them) counts as a space (UR-1); text.c shapes
 * each as a space too. */
static bool is_space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }

/* Length of the UTF-8 prefix of s[0..len) minus its last code point. */
static int back_one_codepoint(const char *s, int len)
{
    while (len > 0) {
        len--;
        if (((unsigned char)s[len] & 0xc0) != 0x80)
            break;
    }
    return len;
}

int bs_text_wrap(const char *s, int total, float width, int max_lines, bs_wrap_measure measure, void *ctx,
                 float ellipsis_w, bs_wrap_line *out)
{
    if (max_lines > BS_WRAP_MAX_LINES)
        max_lines = BS_WRAP_MAX_LINES;
    int start = 0, lines = 0;
    while (start < total && lines < max_lines) {
        while (start < total && is_space(s[start]))
            start++;
        if (start >= total)
            break;
        /* Greedy: extend word by word while it fits. */
        int end = start, best = -1;
        while (end < total) {
            int next = end;
            while (next < total && is_space(s[next]))
                next++;
            while (next < total && !is_space(s[next]))
                next++;
            if (measure(ctx, start, next) > width)
                break;
            best = end = next;
        }
        bool last_line = lines == max_lines - 1;
        int rest = best < 0 ? start : best;
        while (rest < total && is_space(s[rest]))
            rest++;
        if (best >= 0 && !(last_line && rest < total)) {
            out[lines++] = (bs_wrap_line){start, best - start, false};
            start = best;
            continue;
        }
        /* Cut by code points until the line plus "…" fits. */
        int len = total - start;
        for (;;) {
            while (len > 0 && is_space(s[start + len - 1]))
                len--;
            if (len == 0 || measure(ctx, start, start + len) + ellipsis_w <= width)
                break;
            len = back_one_codepoint(s + start, len);
        }
        out[lines++] = (bs_wrap_line){start, len, true};
        break;
    }
    return lines;
}

bs_field_line bs_field_line_fit(float left, float inner_w, float text_w, float caret_gap, float caret_w,
                                float sel_pad)
{
    float over = text_w + caret_gap + caret_w - inner_w;
    float x = over > 0 ? left - over : left;
    float sel_l = x - sel_pad, sel_r = x + text_w + sel_pad;
    if (sel_l < left - sel_pad)
        sel_l = left - sel_pad;
    if (sel_r > left + inner_w + sel_pad)
        sel_r = left + inner_w + sel_pad;
    return (bs_field_line){x, x + text_w + caret_gap, sel_l, sel_r - sel_l};
}
