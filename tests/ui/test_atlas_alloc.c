/* Glyph shelves in the text atlas (src/ui/atlas_alloc.c): shelves by height
 * class, a new shelf when none has room, and when the atlas is full the
 * shelf used longest ago is emptied, never one used in this frame. */
#include "../test.h"
#include "ui/atlas_alloc.h"

static void test_height_classes(void)
{
    CHECK_INT(bs_atlas_alloc_class(0), 0);
    CHECK_INT(bs_atlas_alloc_class(1), 4);
    CHECK_INT(bs_atlas_alloc_class(4), 4);
    CHECK_INT(bs_atlas_alloc_class(5), 8);
    CHECK_INT(bs_atlas_alloc_class(48), 48);
    CHECK_INT(bs_atlas_alloc_class(49), 56);
}

static void test_glyphs_fill_a_shelf_left_to_right(void)
{
    bs_atlas_alloc a;
    bs_atlas_alloc_init(&a, 64, 1);
    bs_atlas_place p;
    CHECK(bs_atlas_alloc_place(&a, 10, 7, 0, &p));
    CHECK_INT(p.x, 0);
    CHECK_INT(p.y, 0);
    CHECK_INT(p.emptied, -1);
    CHECK(bs_atlas_alloc_place(&a, 10, 6, 0, &p)); /* same class (8) */
    CHECK_INT(p.x, 11);
    CHECK_INT(p.y, 0);
    CHECK(bs_atlas_alloc_place(&a, 10, 12, 0, &p)); /* class 12: a new shelf below */
    CHECK_INT(p.x, 0);
    CHECK_INT(p.y, 9);
    CHECK_INT(a.count, 2);
}

static void test_a_full_shelf_starts_another(void)
{
    bs_atlas_alloc a;
    bs_atlas_alloc_init(&a, 64, 1);
    bs_atlas_place p;
    for (int i = 0; i < 3; i++)
        CHECK(bs_atlas_alloc_place(&a, 20, 8, 0, &p)); /* 21 px each: 3 to a 64 px shelf */
    CHECK(bs_atlas_alloc_place(&a, 20, 8, 0, &p));
    CHECK_INT(p.y, 9);
    CHECK_INT(p.x, 0);
}

/* A 32x32 atlas: three 8-high shelves (9 with the gap), one glyph each. */
static void fill_three(bs_atlas_alloc *a)
{
    bs_atlas_alloc_init(a, 32, 1);
    bs_atlas_place p;
    for (long f = 1; f <= 3; f++)
        CHECK(bs_atlas_alloc_place(a, 30, 8, f, &p)); /* frames 1, 2, 3 */
    CHECK_INT(a->count, 3);
}

static void test_full_empties_the_shelf_used_longest_ago(void)
{
    bs_atlas_alloc a;
    fill_three(&a);
    bs_atlas_alloc_touch(&a, 0, 4); /* shelf 0 drawn again in frame 4 */
    bs_atlas_place p;
    CHECK(bs_atlas_alloc_place(&a, 30, 8, 5, &p));
    CHECK_INT(p.emptied, 1); /* last used in frame 2 */
    CHECK_INT(p.shelf, 1);
    CHECK_INT(p.x, 0);
    CHECK_INT(p.y, 9);
}

static void test_a_shelf_used_this_frame_is_never_emptied(void)
{
    bs_atlas_alloc a;
    fill_three(&a);
    for (int s = 0; s < 3; s++)
        bs_atlas_alloc_touch(&a, s, 7);
    bs_atlas_place p;
    CHECK(!bs_atlas_alloc_place(&a, 30, 8, 7, &p)); /* text.c clears it all */
    CHECK(bs_atlas_alloc_place(&a, 30, 8, 8, &p)); /* next frame: fine */
}

static void test_a_taller_glyph_takes_a_tall_enough_shelf(void)
{
    bs_atlas_alloc a;
    bs_atlas_alloc_init(&a, 32, 1);
    bs_atlas_place p;
    CHECK(bs_atlas_alloc_place(&a, 30, 4, 1, &p)); /* class 4, y 0 */
    CHECK(bs_atlas_alloc_place(&a, 30, 12, 2, &p)); /* class 12, y 5 */
    CHECK(bs_atlas_alloc_place(&a, 30, 8, 3, &p)); /* class 8, y 18 */
    CHECK(!bs_atlas_alloc_place(&a, 30, 16, 4, &p) || p.shelf != 0); /* never the 4-high one */
    CHECK(bs_atlas_alloc_place(&a, 30, 10, 4, &p));
    CHECK_INT(p.emptied, 1); /* the 12-high shelf: the only one tall enough */
}

static void test_glyphs_too_big_for_the_atlas(void)
{
    bs_atlas_alloc a;
    bs_atlas_alloc_init(&a, 32, 1);
    bs_atlas_place p;
    CHECK(!bs_atlas_alloc_place(&a, 32, 4, 0, &p));
    CHECK(!bs_atlas_alloc_place(&a, 4, 40, 0, &p));
}

int main(void)
{
    RUN(test_height_classes);
    RUN(test_glyphs_fill_a_shelf_left_to_right);
    RUN(test_a_full_shelf_starts_another);
    RUN(test_full_empties_the_shelf_used_longest_ago);
    RUN(test_a_shelf_used_this_frame_is_never_emptied);
    RUN(test_a_taller_glyph_takes_a_tall_enough_shelf);
    RUN(test_glyphs_too_big_for_the_atlas);
    return test_report();
}
