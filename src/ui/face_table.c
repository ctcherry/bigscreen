#include "ui/face_table.h"

bs_face_find bs_face_table_find(bs_face_table *t, int weight, int px)
{
    int free_slot = -1, oldest = -1;
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++) {
        bs_face_slot *s = &t->slot[i];
        if (!s->live) {
            if (free_slot < 0)
                free_slot = i;
            continue;
        }
        if (s->weight == weight && s->px == px) {
            s->used = ++t->tick;
            return (bs_face_find){i, false, -1};
        }
        if (oldest < 0 || s->used < t->slot[oldest].used)
            oldest = i;
    }
    bs_face_find f = {free_slot, true, -1};
    if (free_slot < 0) {
        f = (bs_face_find){oldest, true, oldest};
        t->evicted++;
    }
    t->slot[f.index] = (bs_face_slot){.live = true, .weight = weight, .px = px, .used = ++t->tick};
    t->made++;
    return f;
}

void bs_face_table_drop(bs_face_table *t, int index)
{
    if (index >= 0 && index < BS_FACE_TABLE_MAX)
        t->slot[index] = (bs_face_slot){0};
}

int bs_face_table_live(const bs_face_table *t)
{
    int n = 0;
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++)
        n += t->slot[i].live;
    return n;
}
