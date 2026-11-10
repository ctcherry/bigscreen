/* Glyph shelves in the text atlas (src/ui/atlas_alloc.c): shelves by height
 * class, a new shelf when none has room, and when the atlas is full the
 * rows used longest ago are emptied (a shelf, or a run of them merged),
 * never rows drawn in this frame. */
#include "../test.h"
#include "ui/atlas_alloc.h"

static bool place(bs_atlas_alloc *a, int w, int h, long frame, bs_atlas_place *p)
{
    return bs_atlas_alloc_place(a, w, h, frame, true, p);
}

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
    CHECK(place(&a, 10, 7, 0, &p));
    CHECK_INT(p.x, 0);
    CHECK_INT(p.y, 0);
    CHECK_INT(p.empty_y1 - p.empty_y0, 0);
    CHECK(place(&a, 10, 6, 0, &p)); /* same class (8) */
    CHECK_INT(p.x, 11);
    CHECK_INT(p.y, 0);
    CHECK(place(&a, 10, 12, 0, &p)); /* class 12: a new shelf below */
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
        CHECK(place(&a, 20, 8, 0, &p)); /* 21 px each: 3 to a 64 px shelf */
    CHECK(place(&a, 20, 8, 0, &p));
    CHECK_INT(p.y, 9);
    CHECK_INT(p.x, 0);
}

/* A 27-row atlas: three 8-high shelves (9 rows with the gap), one wide
 * glyph each, drawn in frames 1, 2, 3. */
static void fill_three(bs_atlas_alloc *a)
{
    bs_atlas_alloc_init(a, 27, 1);
    bs_atlas_place p;
    for (long f = 1; f <= 3; f++)
        CHECK(place(a, 25, 8, f, &p));
    CHECK_INT(a->count, 3);
    CHECK_INT(a->next_y, 27);
}

static void test_full_empties_the_shelf_used_longest_ago(void)
{
    bs_atlas_alloc a;
    fill_three(&a);
    bs_atlas_alloc_touch(&a, 3, 4); /* a glyph on shelf 0 drawn again in frame 4 */
    bs_atlas_place p;
    CHECK(place(&a, 25, 8, 5, &p));
    CHECK_INT(p.y, 9); /* shelf 1, last used in frame 2 */
    CHECK_INT(p.x, 0);
    CHECK_INT(p.empty_y0, 9);
    CHECK_INT(p.empty_y1, 18);
}

static void test_rows_used_this_frame_are_never_emptied(void)
{
    bs_atlas_alloc a;
    fill_three(&a);
    for (int y = 0; y < 27; y += 9)
        bs_atlas_alloc_touch(&a, y, 7);
    bs_atlas_place p;
    CHECK(!place(&a, 25, 8, 7, &p)); /* text.c clears it all */
    CHECK(place(&a, 25, 8, 8, &p));  /* next frame: fine */
}

static void test_ahead_of_need_takes_only_free_room(void)
{
    bs_atlas_alloc a;
    fill_three(&a);
    bs_atlas_place p;
    CHECK(!bs_atlas_alloc_place(&a, 25, 8, 100, false, &p));
    CHECK(bs_atlas_alloc_place(&a, 25, 8, 100, true, &p));
}

static void test_a_taller_glyph_merges_neighbours_used_longest_ago(void)
{
    bs_atlas_alloc a;
    fill_three(&a); /* shelves at 0, 9, 18 */
    bs_atlas_alloc_touch(&a, 0, 10);
    bs_atlas_place p;
    /* 14 high (class 16, 17 rows): no shelf is that tall; shelves 1 and 2
     * (frames 2 and 3) together are 18 rows. */
    CHECK(place(&a, 20, 14, 11, &p));
    CHECK_INT(p.y, 9);
    CHECK_INT(p.empty_y0, 9);
    CHECK_INT(p.empty_y1, 27);
    CHECK_INT(a.count, 2);
    CHECK_INT(a.shelves[1].h, 16);
    /* The glyph's rows are now used in frame 11: a second one can't take
     * them in the same frame, and shelf 0 is in use too. */
    bs_atlas_alloc_touch(&a, 0, 11);
    CHECK(!place(&a, 25, 14, 11, &p));
}

static void test_a_merge_keeps_what_is_left_as_a_shelf(void)
{
    bs_atlas_alloc a;
    bs_atlas_alloc_init(&a, 64, 1);
    bs_atlas_place p;
    for (long f = 1; f <= 7; f++)
        CHECK(place(&a, 60, 8, f, &p)); /* 7 shelves of 9 rows: 63 */
    bs_atlas_alloc_touch(&a, 0, 50);
    /* Class 12 (13 rows): shelves 1 and 2 (18 rows), 5 rows left over. */
    CHECK(place(&a, 30, 12, 51, &p));
    CHECK_INT(p.y, 9);
    CHECK_INT(a.count, 7);
    CHECK_INT(a.shelves[1].h, 12);
    CHECK_INT(a.shelves[2].y, 22);
    CHECK_INT(a.shelves[2].h, 4);
    CHECK_INT(a.shelves[3].y, 27); /* the rest unmoved */
}

static void test_glyphs_too_big_for_the_atlas(void)
{
    bs_atlas_alloc a;
    bs_atlas_alloc_init(&a, 32, 1);
    bs_atlas_place p;
    CHECK(!place(&a, 32, 4, 0, &p));
    CHECK(!place(&a, 4, 40, 0, &p));
}

int main(void)
{
    RUN(test_height_classes);
    RUN(test_glyphs_fill_a_shelf_left_to_right);
    RUN(test_a_full_shelf_starts_another);
    RUN(test_full_empties_the_shelf_used_longest_ago);
    RUN(test_rows_used_this_frame_are_never_emptied);
    RUN(test_ahead_of_need_takes_only_free_room);
    RUN(test_a_taller_glyph_merges_neighbours_used_longest_ago);
    RUN(test_a_merge_keeps_what_is_left_as_a_shelf);
    RUN(test_glyphs_too_big_for_the_atlas);
    return test_report();
}
