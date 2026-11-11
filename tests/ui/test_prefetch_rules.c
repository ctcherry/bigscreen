/* Which art the painters prefetch (src/ui/prefetch_rules.c, ticket 31):
 * the direction, how far ahead, and what is dropped when it goes stale. */
#include "../test.h"
#include "ui/prefetch_rules.h"

static const bs_prefetch_reach GRID = {.screens = 1.0f, .run_screens = 2.0f, .min_ahead = 2, .behind = 1};

/* Moves of one slot, `gap_ms` apart, from slot `from`. */
static double moves(bs_prefetch_track *t, float from, int n, int step, double t0, double gap_ms)
{
    for (int i = 1; i <= n; i++)
        bs_prefetch_note(t, from + (float)(i * step), 3, t0 + gap_ms * i);
    return t0 + gap_ms * n;
}

static void test_forward_until_a_move_says_otherwise(void)
{
    bs_prefetch_track t = {0};
    CHECK_INT(bs_prefetch_dir(&t), 1);
    bs_prefetch_note(&t, 5, 3, 0); /* the first target only sets where it is */
    CHECK_INT(bs_prefetch_dir(&t), 1);
    CHECK_INT(t.resets, 0);
    bs_prefetch_note(&t, 4, 3, 100);
    CHECK_INT(bs_prefetch_dir(&t), -1);
    bs_prefetch_note(&t, 4, 3, 200); /* no move */
    CHECK_INT(bs_prefetch_dir(&t), -1);
    CHECK_INT(t.run, 1);
}

static void test_a_reversal_starts_afresh(void)
{
    bs_prefetch_track t = {0};
    bs_prefetch_note(&t, 0, 3, 0);
    double now = moves(&t, 0, 5, 1, 0, 125);
    CHECK(bs_prefetch_running(&t, now));
    unsigned resets = t.resets;
    bs_prefetch_note(&t, 4, 3, now + 125);
    CHECK_INT(bs_prefetch_dir(&t), -1);
    CHECK_INT(t.run, 1);
    CHECK_INT(t.resets, resets + 1);
    CHECK(!bs_prefetch_running(&t, now + 125));
}

static void test_a_jump_starts_afresh_in_its_direction(void)
{
    bs_prefetch_track t = {0};
    bs_prefetch_note(&t, 40, 3, 0);
    double now = moves(&t, 40, 5, 1, 0, 125);
    bs_prefetch_note(&t, 12, 3, now + 300); /* a letter-strip jump up */
    CHECK_INT(bs_prefetch_dir(&t), -1);
    CHECK_INT(t.run, 0);
    CHECK_INT(t.resets, 1);
    CHECK(!bs_prefetch_running(&t, now + 300));
    bs_prefetch_note(&t, 30, 3, now + 600); /* and down again */
    CHECK_INT(bs_prefetch_dir(&t), 1);
    CHECK_INT(t.resets, 2);
}

/* A held key's repeat (8 Hz, then 16) is a run; taps a second apart are not. */
static void test_quick_moves_make_a_run(void)
{
    bs_prefetch_track t = {0};
    bs_prefetch_note(&t, 0, 3, 0);
    moves(&t, 0, 2, 1, 0, 125);
    CHECK(!bs_prefetch_running(&t, 250)); /* two moves: not yet */
    moves(&t, 2, 1, 1, 250, 125);
    CHECK(bs_prefetch_running(&t, 375));

    bs_prefetch_track slow = {0};
    bs_prefetch_note(&slow, 0, 3, 0);
    moves(&slow, 0, 6, 1, 0, 1000);
    CHECK_INT(slow.run, 1);
    CHECK(!bs_prefetch_running(&slow, 6000));
}

static void test_a_run_lingers_then_ends(void)
{
    bs_prefetch_track t = {0};
    bs_prefetch_note(&t, 0, 3, 0);
    double now = moves(&t, 0, 4, 1, 0, 62);
    CHECK(bs_prefetch_running(&t, now + BS_PREFETCH_RUN_LINGER_MS));
    CHECK(!bs_prefetch_running(&t, now + BS_PREFETCH_RUN_LINGER_MS + 1));
}

static void test_the_reach(void)
{
    bs_prefetch_track t = {0};
    CHECK_INT(bs_prefetch_ahead(&t, &GRID, 4, 0), 4); /* a screen */
    CHECK_INT(bs_prefetch_ahead(&t, &GRID, 1, 0), 2); /* at least min_ahead */
    bs_prefetch_note(&t, 0, 3, 0);
    double now = moves(&t, 0, 4, 1, 0, 125);
    CHECK_INT(bs_prefetch_ahead(&t, &GRID, 4, now), 8); /* two screens in a run */
    bs_prefetch_reach half = {.screens = 0.5f, .run_screens = 1.5f, .min_ahead = 1, .behind = 1};
    CHECK_INT(bs_prefetch_ahead(&t, &half, 4, now + 5000), 2);
    CHECK_INT(bs_prefetch_ahead(&t, &half, 3, now), 5); /* rounded up */
}

static void test_slots_come_nearest_first_ahead_then_behind(void)
{
    bs_prefetch_track t = {0};
    int out[16];
    /* Rows 10-13 in view, going down: 14-17 ahead, then 9. */
    int n = bs_prefetch_slots(&t, &GRID, 10, 13, 100, 0, out, 16);
    CHECK_INT(n, 5);
    CHECK_INT(out[0], 14);
    CHECK_INT(out[3], 17);
    CHECK_INT(out[4], 9);
    /* Going up: 9-6 ahead, then 14. */
    bs_prefetch_note(&t, 10, 3, 0);
    bs_prefetch_note(&t, 9, 3, 100);
    n = bs_prefetch_slots(&t, &GRID, 10, 13, 100, 100, out, 16);
    CHECK_INT(n, 5);
    CHECK_INT(out[0], 9);
    CHECK_INT(out[3], 6);
    CHECK_INT(out[4], 14);
}

static void test_slots_stop_at_the_ends(void)
{
    bs_prefetch_track t = {0};
    int out[16];
    int n = bs_prefetch_slots(&t, &GRID, 0, 3, 6, 0, out, 16); /* 2 rows below, none above */
    CHECK_INT(n, 2);
    CHECK_INT(out[0], 4);
    CHECK_INT(out[1], 5);
    n = bs_prefetch_slots(&t, &GRID, 0, 3, 4, 0, out, 16); /* all in view */
    CHECK_INT(n, 0);
    n = bs_prefetch_slots(&t, &GRID, 10, 13, 100, 0, out, 2); /* the caller's room */
    CHECK_INT(n, 2);
    /* Jumped to the top (Home, a new search): the window turns down. */
    bs_prefetch_note(&t, 30, 3, 0);
    bs_prefetch_note(&t, 0, 3, 100);
    CHECK_INT(bs_prefetch_dir(&t), -1);
    n = bs_prefetch_slots(&t, &GRID, 0, 3, 100, 100, out, 16);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], 4);
    CHECK_INT(out[3], 7);
    /* And at the bottom, going down, it turns up. */
    bs_prefetch_note(&t, 96, 3, 200);
    n = bs_prefetch_slots(&t, &GRID, 96, 99, 100, 200, out, 16);
    CHECK_INT(n, 4);
    CHECK_INT(out[0], 95);
    n = bs_prefetch_slots(&t, &GRID, 10, 13, 100, 0, out, 2);
    CHECK_INT(n, 2);
    CHECK_INT(bs_prefetch_slots(&t, &GRID, 0, -1, 0, 0, out, 16), 0);
}

/* In view, the leading edge first: going down, the bottom row. */
static void test_in_view_from_the_leading_edge(void)
{
    bs_prefetch_track t = {0};
    CHECK_INT(bs_prefetch_in_view(&t, 10, 13, 0), 13);
    CHECK_INT(bs_prefetch_in_view(&t, 10, 13, 3), 10);
    bs_prefetch_note(&t, 10, 3, 0);
    bs_prefetch_note(&t, 9, 3, 100);
    CHECK_INT(bs_prefetch_in_view(&t, 10, 13, 0), 10);
    CHECK_INT(bs_prefetch_in_view(&t, 10, 13, 3), 13);
}

static void test_stale_prefetches_are_dropped_and_shown_art_is_not(void)
{
    /* Frame 10's start: asked for in frame 9 (the last drawn) or 8 stays. */
    CHECK(!bs_prefetch_drop_decoded(10, 9, false));
    CHECK(!bs_prefetch_drop_decoded(10, 8, false));
    CHECK(bs_prefetch_drop_decoded(10, 7, false));
    /* Art that was on screen keeps the 30-frame rule. */
    CHECK(!bs_prefetch_drop_decoded(10, 7, true));
    CHECK(!bs_prefetch_drop_decoded(0, 0, false));
}

/* Tiers: the slot about to scroll in is near, the way it moves. */
static void test_the_near_slot_leads_the_window(void)
{
    bs_prefetch_track t = {0};
    int out[16];
    /* Rows 10-13 in view, going down: row 14 is near, and leads the slots. */
    int n = bs_prefetch_slots(&t, &GRID, 10, 13, 100, 0, out, 16);
    CHECK_INT(bs_prefetch_near(&t, 10, 13, 100), 1);
    CHECK(n >= 1);
    CHECK_INT(out[0], 14);
    /* Going up: row 9. */
    bs_prefetch_note(&t, 10, 3, 0);
    bs_prefetch_note(&t, 9, 3, 100);
    bs_prefetch_slots(&t, &GRID, 10, 13, 100, 100, out, 16);
    CHECK_INT(bs_prefetch_near(&t, 10, 13, 100), 1);
    CHECK_INT(out[0], 9);
    /* At the top going up, the window turns down: row 4 is near. */
    bs_prefetch_slots(&t, &GRID, 0, 3, 100, 100, out, 16);
    CHECK_INT(bs_prefetch_near(&t, 0, 3, 100), 1);
    CHECK_INT(out[0], 4);
    /* Nothing ahead either way (all in view), or nothing at all. */
    CHECK_INT(bs_prefetch_near(&t, 0, 3, 4), 0);
    CHECK_INT(bs_prefetch_near(&t, 0, -1, 0), 0);
}

/* One loader stays for visible and near art; a lone loader takes deep
 * work only when it has none. */
static void test_deep_prefetches_leave_a_loader(void)
{
    CHECK(bs_prefetch_deep_may_start(0, 2));
    CHECK(!bs_prefetch_deep_may_start(1, 2));
    CHECK(bs_prefetch_deep_may_start(1, 3));
    CHECK(!bs_prefetch_deep_may_start(2, 3));
    CHECK(bs_prefetch_deep_may_start(0, 1));
    CHECK(!bs_prefetch_deep_may_start(1, 1));
}

/* Queued deep prefetches make way for visible and near loads. */
static void test_deep_prefetches_make_way(void)
{
    CHECK_INT(bs_prefetch_preempt(3, 6, 2, 3), 0); /* room enough */
    CHECK_INT(bs_prefetch_preempt(6, 6, 2, 4), 2);
    CHECK_INT(bs_prefetch_preempt(6, 6, 5, 3), 3); /* only the deep ones go */
    CHECK_INT(bs_prefetch_preempt(6, 6, 2, 0), 0);
    CHECK_INT(bs_prefetch_preempt(5, 6, 0, 5), 0);
}

static void test_the_default_follows_the_framebuffer(void)
{
    /* 1080p and a little over: direction-aware; 1440p and 4K: fixed. */
    CHECK(bs_prefetch_directed(-1, 1920, 1080));
    CHECK(bs_prefetch_directed(-1, 1280, 720));
    CHECK(bs_prefetch_directed(-1, 2100, 1200));
    CHECK(!bs_prefetch_directed(-1, 2560, 1440));
    CHECK(!bs_prefetch_directed(-1, 3840, 2160));
    /* The override wins at any size. */
    CHECK(!bs_prefetch_directed(0, 1920, 1080));
    CHECK(bs_prefetch_directed(1, 3840, 2160));
}

int main(void)
{
    RUN(test_forward_until_a_move_says_otherwise);
    RUN(test_a_reversal_starts_afresh);
    RUN(test_a_jump_starts_afresh_in_its_direction);
    RUN(test_quick_moves_make_a_run);
    RUN(test_a_run_lingers_then_ends);
    RUN(test_the_reach);
    RUN(test_slots_come_nearest_first_ahead_then_behind);
    RUN(test_slots_stop_at_the_ends);
    RUN(test_in_view_from_the_leading_edge);
    RUN(test_stale_prefetches_are_dropped_and_shown_art_is_not);
    RUN(test_the_near_slot_leads_the_window);
    RUN(test_deep_prefetches_leave_a_loader);
    RUN(test_deep_prefetches_make_way);
    RUN(test_the_default_follows_the_framebuffer);
    return test_report();
}
