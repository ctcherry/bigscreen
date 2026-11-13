/* Which font faces text.c keeps (src/ui/face_table.c, US-6): one per
 * (weight, pixel size); when full, the least recently used goes, alone. */
#include "../test.h"
#include "ui/face_table.h"

#include <string.h>

static void test_a_face_is_made_once_and_found_after(void)
{
    bs_face_table t;
    memset(&t, 0, sizeof t);
    bs_face_find a = bs_face_table_find(&t, 2, 40);
    CHECK(a.made);
    CHECK_INT(a.evicted, -1);
    bs_face_find b = bs_face_table_find(&t, 1, 40); /* another weight, same size */
    CHECK(b.made);
    CHECK(b.index != a.index);
    bs_face_find again = bs_face_table_find(&t, 2, 40);
    CHECK(!again.made);
    CHECK_INT(again.index, a.index);
    CHECK_INT(bs_face_table_live(&t), 2);
    CHECK_INT(t.made, 2);
}

/* The table holds every fixed size a session uses: filling it evicts
 * nothing. */
static void test_a_full_table_evicts_nothing_until_one_more(void)
{
    bs_face_table t;
    memset(&t, 0, sizeof t);
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++)
        CHECK_INT(bs_face_table_find(&t, i % 3, 20 + i).evicted, -1);
    CHECK_INT(bs_face_table_live(&t), BS_FACE_TABLE_MAX);
    CHECK_INT(t.evicted, 0);
    bs_face_find f = bs_face_table_find(&t, 0, 500);
    CHECK(f.made);
    CHECK(f.evicted >= 0);
    CHECK_INT(f.index, f.evicted);
    CHECK_INT(t.evicted, 1);
    CHECK_INT(bs_face_table_live(&t), BS_FACE_TABLE_MAX); /* one went, one came: no start over */
}

static void test_the_least_recently_used_face_goes_and_only_it(void)
{
    bs_face_table t;
    memset(&t, 0, sizeof t);
    int idx[BS_FACE_TABLE_MAX];
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++)
        idx[i] = bs_face_table_find(&t, 1, 10 + i).index;
    /* Use every face again but the fifth: it is now the oldest. */
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++)
        if (i != 4)
            CHECK(!bs_face_table_find(&t, 1, 10 + i).made);
    bs_face_find f = bs_face_table_find(&t, 2, 99);
    CHECK_INT(f.evicted, idx[4]);
    /* Everything else is still found, unmade. */
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++)
        if (i != 4)
            CHECK(!bs_face_table_find(&t, 1, 10 + i).made);
    CHECK(!bs_face_table_find(&t, 2, 99).made);
    /* The evicted size comes back by evicting the next oldest: the first. */
    bs_face_find back = bs_face_table_find(&t, 1, 14);
    CHECK(back.made);
    CHECK_INT(back.evicted, idx[0]);
}

static void test_a_dropped_slot_is_reused_without_evicting(void)
{
    bs_face_table t;
    memset(&t, 0, sizeof t);
    for (int i = 0; i < BS_FACE_TABLE_MAX; i++)
        bs_face_table_find(&t, 0, 10 + i);
    bs_face_find f = bs_face_table_find(&t, 0, 9);
    bs_face_table_drop(&t, f.index); /* making it failed */
    CHECK_INT(bs_face_table_live(&t), BS_FACE_TABLE_MAX - 1);
    bs_face_find g = bs_face_table_find(&t, 0, 8);
    CHECK(g.made);
    CHECK_INT(g.index, f.index);
    CHECK_INT(g.evicted, -1);
}

int main(void)
{
    RUN(test_a_face_is_made_once_and_found_after);
    RUN(test_a_full_table_evicts_nothing_until_one_more);
    RUN(test_the_least_recently_used_face_goes_and_only_it);
    RUN(test_a_dropped_slot_is_reused_without_evicting);
    return test_report();
}
