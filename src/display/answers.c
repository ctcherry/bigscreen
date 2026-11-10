/* The answer queue; see display_os.h. */
#include "display/display_os.h"

void bs_display_answers_push(bs_display_answers *q, const bs_display_answer *a)
{
    if (q->count == BS_DISPLAY_ANSWERS_MAX) {
        q->head = (q->head + 1) % BS_DISPLAY_ANSWERS_MAX;
        q->count--;
    }
    q->items[(q->head + q->count) % BS_DISPLAY_ANSWERS_MAX] = *a;
    q->count++;
}

bool bs_display_answers_take(bs_display_answers *q, bs_display_answer *out)
{
    if (!q->count)
        return false;
    *out = q->items[q->head];
    q->head = (q->head + 1) % BS_DISPLAY_ANSWERS_MAX;
    q->count--;
    return true;
}

bool bs_display_answers_has(const bs_display_answers *q, uint32_t id)
{
    for (size_t i = 0; i < q->count; i++) {
        const bs_display_answer *a = &q->items[(q->head + i) % BS_DISPLAY_ANSWERS_MAX];
        if (a->kind == BS_DISPLAY_ANSWER_RESULT && a->id == id)
            return true;
    }
    return false;
}

bool bs_display_answers_take_id(bs_display_answers *q, uint32_t id, bs_display_answer *out)
{
    for (size_t i = 0; i < q->count; i++) {
        size_t at = (q->head + i) % BS_DISPLAY_ANSWERS_MAX;
        if (q->items[at].kind != BS_DISPLAY_ANSWER_RESULT || q->items[at].id != id)
            continue;
        *out = q->items[at];
        /* Close the gap, keeping the order. */
        for (size_t j = i; j + 1 < q->count; j++)
            q->items[(q->head + j) % BS_DISPLAY_ANSWERS_MAX] = q->items[(q->head + j + 1) % BS_DISPLAY_ANSWERS_MAX];
        q->count--;
        return true;
    }
    return false;
}
