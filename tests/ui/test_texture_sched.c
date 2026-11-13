/* The texture cache's scheduling rules (src/ui/texture_sched.c): the cases
 * behind UR-4, UR-5 and UR-9, and the cap and prefetch rules of tickets 27,
 * 31 and 41. No GL, no threads. */
#include "../test.h"
#include "ui/texture_sched.h"
#include "ui/texture_rules.h"

#define MB ((size_t)1 << 20)
#define POSTER ((size_t)460700)    /* 240x360 with mips (bs_fit_texture_bytes) */
#define LANDSCAPE ((size_t)750000) /* 500x282 with mips, about */

typedef bs_texsched_item item;
#define PTRS(name, arr) const item *name[sizeof(arr) / sizeof(arr[0])]; \
    for (size_t i_ = 0; i_ < sizeof(arr) / sizeof(arr[0]); i_++) name[i_] = &arr[i_]

/* ---- UR-9 ---- */

static void test_a_visible_ask_after_a_prefetch_in_one_frame_still_loads_as_visible(void)
{
    /* Home: the focused row prefetches X, then a row below shows X. */
    bool on_now = false, on_soon = false;
    bs_texsched_list l = bs_texsched_list_for(false, true, on_now, on_soon);
    CHECK_INT(l, BS_TEXSCHED_LIST_SOON);
    on_soon = true;
    l = bs_texsched_list_for(true, true, on_now, on_soon);
    CHECK_INT(l, BS_TEXSCHED_LIST_NOW); /* before the fix: none, and X never loaded */
    on_now = true;
    /* bs_textures_ask then bs_textures_get: listed once. */
    CHECK_INT(bs_texsched_list_for(true, true, on_now, on_soon), BS_TEXSCHED_LIST_NONE);
    /* The other order: shown first, then prefetched: one listing, visible. */
    CHECK_INT(bs_texsched_list_for(true, true, false, false), BS_TEXSCHED_LIST_NOW);
    CHECK_INT(bs_texsched_list_for(false, true, true, false), BS_TEXSCHED_LIST_NONE);
    /* Loaded, loading or missing: no list. */
    CHECK_INT(bs_texsched_list_for(true, false, false, false), BS_TEXSCHED_LIST_NONE);
    CHECK_INT(bs_texsched_list_for(false, false, false, false), BS_TEXSCHED_LIST_NONE);
}

static void test_a_card_drawn_without_art_holds_prefetches_back_not_visible_loads(void)
{
    /* X on screen without its art: shown_waiting is 1. No prefetch starts,
     * which is why X must be on the visible list to load at all. */
    CHECK(!bs_texsched_prefetch_open(0, 1));
    CHECK(bs_texsched_prefetch_open(0, 0));
    CHECK(bs_texsched_prefetch_open(4, 0));
    CHECK(!bs_texsched_prefetch_open(5, 0)); /* the last slot is visible art's */
}

/* ---- The loaders' queue ---- */

/* UR-19: at the resident cap, posters only asked for (not drawn) are asked,
 * loaded and dropped again every frame; card D, drawn this frame without
 * its art, was listed after them and never got a loader. */
static void test_ur19_a_card_on_screen_goes_to_the_loaders_before_art_only_asked_for(void)
{
    item a[] = {
        {.last_wanted = 50, .drawn = 0},  /* asked, never drawn */
        {.last_wanted = 50, .drawn = 40}, /* asked, drawn long ago */
        {.last_wanted = 50, .drawn = 0},
        {.last_wanted = 50, .drawn = 51}, /* D: drawn this frame (frame 50) */
        {.last_wanted = 50, .drawn = 51}, /* another card on screen, asked after D */
    };
    PTRS(now, a);
    size_t order[5];
    CHECK_INT(bs_texsched_visible_order(now, 5, 50, order), 5);
    CHECK_INT(order[0], 3);
    CHECK_INT(order[1], 4);
    CHECK_INT(order[2], 0); /* then the rest, as asked */
    CHECK_INT(order[3], 1);
    CHECK_INT(order[4], 2);
    /* The painters' usual frame (ask, then draw, all of it): the order asked. */
    item b[] = {{.last_wanted = 7, .drawn = 8}, {.last_wanted = 7, .drawn = 8}, {.last_wanted = 7, .drawn = 8}};
    PTRS(now2, b);
    CHECK_INT(bs_texsched_visible_order(now2, 3, 7, order), 3);
    CHECK_INT(order[0], 0);
    CHECK_INT(order[1], 1);
    CHECK_INT(order[2], 2);
}

static void test_queued_loads_nobody_asked_for_this_frame_are_cancelled(void)
{
    item a[] = {
        {.last_wanted = 9, .soon = true, .rank = 4},  /* left the window */
        {.last_wanted = 10, .soon = true, .rank = 7},
        {.last_wanted = 10, .soon = false, .rank = 9, .drawn = 11},
        {.last_wanted = 10, .soon = true, .rank = 2},
        {.last_wanted = 10, .soon = true, .rank = 5, .drawn = 11}, /* scrolled into view */
    };
    item *jobs[5];
    for (int i = 0; i < 5; i++)
        jobs[i] = &a[i];
    size_t order[5];
    size_t kept = bs_texsched_order_jobs(jobs, 5, 10, order);
    CHECK_INT(kept, 4);
    /* On screen first, as they were; then prefetches nearest first. */
    CHECK_INT(order[0], 2);
    CHECK_INT(order[1], 4);
    CHECK_INT(order[2], 3);
    CHECK_INT(order[3], 1);
    CHECK(!a[4].soon); /* it counts as on screen from now */
    CHECK(a[3].soon);
}

static void test_a_visible_load_goes_ahead_of_every_queued_prefetch(void)
{
    item a[] = {{.soon = false}, {.soon = false}, {.soon = true}, {.soon = true}};
    PTRS(jobs, a);
    CHECK_INT(bs_texsched_job_slot(jobs, 4, false), 2);
    CHECK_INT(bs_texsched_job_slot(jobs, 4, true), 4);
    CHECK_INT(bs_texsched_job_slot(jobs + 2, 2, false), 0); /* only prefetches queued: first */
    CHECK_INT(bs_texsched_job_slot(jobs, 2, false), 2);
    CHECK_INT(bs_texsched_job_slot(jobs, 0, false), 0);
    CHECK_INT(bs_texsched_job_slot(jobs, 0, true), 0);
}

/* ---- Prefetch room ---- */

static void test_prefetches_use_what_is_left_of_the_caps(void)
{
    bs_texsched_load s = {.cap = 192 * MB, .decoded_cap = 48 * MB, .resident_bytes = 100 * MB, .decoded_bytes = 4 * MB,
                          .avg = POSTER, .queued = 2, .loop_uploads = true};
    /* Plenty of resident room: half the decoded cap decides. */
    CHECK(bs_texsched_room_wanted(&s) == 0);
    CHECK(bs_texsched_prefetch_room(&s) == 24 * MB - 4 * MB - 2 * POSTER);
    /* With the upload thread, queued loads never wait decoded on the loop. */
    s.loop_uploads = false;
    CHECK(bs_texsched_prefetch_room(&s) == 20 * MB);
    /* Visible art's half of the decoded cap is not for prefetches. */
    s.decoded_bytes = 24 * MB;
    CHECK(bs_texsched_prefetch_room(&s) == 0);
}

static void test_near_the_resident_cap_old_art_is_asked_to_go_a_batch_at_a_time(void)
{
    bs_texsched_load s = {.cap = 192 * MB, .decoded_cap = 48 * MB, .resident_bytes = 192 * MB - POSTER / 2,
                          .decoded_bytes = 0, .avg = POSTER, .queued = 0, .loop_uploads = true};
    /* One more poster doesn't fit: 8 posters' worth of old art should go. */
    CHECK(bs_texsched_room_wanted(&s) == 8 * POSTER - POSTER / 2);
    CHECK(bs_texsched_prefetch_room(&s) == POSTER / 2);
    CHECK_INT(bs_texsched_prefetch_starts(3, 0, bs_texsched_prefetch_room(&s), POSTER), 0);
    /* Decoded art piling up is not something eviction can fix. */
    s.resident_bytes = 100 * MB;
    s.decoded_bytes = 92 * MB;
    CHECK(bs_texsched_room_wanted(&s) == 0);
    CHECK(bs_texsched_prefetch_room(&s) == 0);
}

static void test_prefetches_start_while_slots_and_room_last(void)
{
    CHECK_INT(bs_texsched_prefetch_starts(10, 0, 100 * POSTER, POSTER), 5); /* a slot stays free */
    CHECK_INT(bs_texsched_prefetch_starts(10, 3, 100 * POSTER, POSTER), 2);
    CHECK_INT(bs_texsched_prefetch_starts(10, 0, 2 * POSTER + 1, POSTER), 2);
    CHECK_INT(bs_texsched_prefetch_starts(1, 0, 100 * POSTER, POSTER), 1);
    CHECK_INT(bs_texsched_prefetch_starts(10, 0, POSTER - 1, POSTER), 0);
}

/* ---- Upload order ---- */

static void test_art_on_screen_uploads_before_prefetched_art(void)
{
    /* Frame 20's begin_frame: drawn == 20 means drawn in frame 19. */
    item a[] = {
        {.last_wanted = 19, .drawn = 0, .rank = 0},   /* prefetched, nearest */
        {.last_wanted = 19, .drawn = 20, .rank = 30}, /* on screen, asked late */
        {.last_wanted = 19, .drawn = 20, .rank = 3},  /* on screen, the leading edge */
        {.last_wanted = 18, .drawn = 19, .rank = 1},  /* scrolled off a frame ago */
    };
    PTRS(w, a);
    CHECK_INT(bs_texsched_next_upload(w, 4, 20, true), 2);
    /* The fixed margin (4K): drawn most lately, then wanted most lately; the first of equals. */
    CHECK_INT(bs_texsched_next_upload(w, 4, 20, false), 1);
    CHECK_INT(bs_texsched_next_upload(w, 0, 20, true), -1);
    CHECK_INT(bs_texsched_next_upload(w, 1, 20, true), 0);
}

/* ---- UR-4 ---- */

static void test_ur4_a_prefetch_waits_for_room_and_no_pump_can_change_that(void)
{
    /* 436 posters resident of a 192 MB cap: room for one more, not two.
     * A prefetch P starts (there is room for one); a frame later a card D
     * comes into view and its upload takes that room. */
    size_t cap = 192 * MB, resident = 437 * POSTER;
    CHECK(POSTER == bs_fit_texture_bytes(240, 360, true));
    CHECK(resident <= cap && resident + POSTER > cap);
    item p = {.last_wanted = 50, .drawn = 0, .bytes = POSTER};
    const item *w[] = {&p};
    CHECK_INT(bs_texsched_next_upload(w, 1, 51, true), 0);
    CHECK_INT(bs_texsched_upload_gate(&p, 51, true, resident, cap, true, true), BS_TEXSCHED_WAIT_ROOM);
    /* The same answer however often it is asked without a frame. Nothing
     * was started, no fence is out: bs_fit_pump_blocked (texture_rules.h,
     * the loop design) is then true and the loop stops pumping. */
    CHECK_INT(bs_texsched_upload_gate(&p, 51, true, resident, cap, true, true), BS_TEXSCHED_WAIT_ROOM);
    /* Art on screen never waits for room: eviction at the frame's end makes it. */
    item d = {.last_wanted = 50, .drawn = 51, .bytes = POSTER};
    CHECK_INT(bs_texsched_upload_gate(&d, 51, true, resident, cap, true, true), BS_TEXSCHED_GO);
    /* The fixed margin (4K) has no such wait. */
    CHECK_INT(bs_texsched_upload_gate(&p, 51, false, resident, cap, true, true), BS_TEXSCHED_GO);
}

static void test_ur4_a_prefetch_bigger_than_the_average_it_was_let_in_by(void)
{
    /* Room is reserved by the average (a poster); a landscape card is
     * bigger, so it can be let in and then not fit. */
    size_t cap = 192 * MB;
    bs_texsched_load s = {.cap = cap, .decoded_cap = 48 * MB, .resident_bytes = cap - POSTER - 1000, .avg = POSTER,
                          .loop_uploads = true};
    CHECK_INT(bs_texsched_prefetch_starts(1, 0, bs_texsched_prefetch_room(&s), s.avg), 1);
    item l = {.last_wanted = 50, .drawn = 0, .bytes = LANDSCAPE};
    CHECK_INT(bs_texsched_upload_gate(&l, 51, true, s.resident_bytes, cap, false, true), BS_TEXSCHED_WAIT_ROOM);
}

static void test_ur4_storage_costlier_than_the_budget_is_spaced_by_drawn_frames(void)
{
    /* iris at 4K: new storage about 5 ms against the pump's 3 ms budget.
     * Storage was made in frame 100 (made_frame 101). */
    bs_texsched_storage s = bs_texsched_storage_step(true, 0.0, 3.0, 5.0, 5.0, 101, 101);
    CHECK(s.alone);
    CHECK(!s.may_make); /* one in two frames, and frame 101 is too soon */
    s = bs_texsched_storage_step(true, 0.0, 3.0, 5.0, 5.0, 101, 101);
    CHECK(!s.may_make); /* a second pump in frame 101: still no; only a frame changes it */
    s = bs_texsched_storage_step(true, 0.0, 3.0, 5.0, 5.0, 101, 102);
    CHECK(s.may_make && s.alone);
    /* Never made (made_frame 0) is not special: it counts as made before frame 0. */
    s = bs_texsched_storage_step(true, 0.0, 3.0, 5.0, 5.0, 0, 0);
    CHECK(!s.may_make);
    s = bs_texsched_storage_step(true, 0.0, 3.0, 5.0, 5.0, 0, 1);
    CHECK(s.may_make && s.alone);
    /* However costly, it waits 8 frames at most. */
    s = bs_texsched_storage_step(true, 0.0, 1.0, 40.0, 40.0, 101, 107);
    CHECK(!s.may_make);
    s = bs_texsched_storage_step(true, 0.0, 1.0, 40.0, 40.0, 101, 108);
    CHECK(s.may_make);
    /* Not new storage: a pooled texture starts whatever the estimate says. */
    item e = {.last_wanted = 100, .drawn = 101, .bytes = POSTER};
    CHECK_INT(bs_texsched_upload_gate(&e, 101, true, 0, 192 * MB, true, false), BS_TEXSCHED_GO);
    CHECK_INT(bs_texsched_upload_gate(&e, 101, true, 0, 192 * MB, false, false), BS_TEXSCHED_WAIT_STORAGE);
}

static void test_cheap_storage_is_made_first_or_later_when_it_fits(void)
{
    /* A poster's 0.1 ms in a 1 ms frame. */
    bs_texsched_storage s = bs_texsched_storage_step(true, 0.1, 1.0, 0.1, 0.1, 50, 50);
    CHECK(s.may_make && !s.alone);
    s = bs_texsched_storage_step(true, 0.3, 1.0, 0.1, 0.1, 50, 50);
    CHECK(!s.may_make); /* over a quarter spent before the first step */
    s = bs_texsched_storage_step(false, 0.8, 1.0, 3.0, 0.08, 50, 50);
    CHECK(s.may_make && !s.alone); /* later: the median of recent ones decides, not the mean an odd slow one lifted */
    s = bs_texsched_storage_step(false, 0.8, 1.0, 0.1, 0.3, 50, 50);
    CHECK(!s.may_make);
}

/* ---- Decoded art dropped before its upload ---- */

static void test_decoded_art_is_dropped_stale_out_of_the_window_or_over_the_cap(void)
{
    item a[] = {
        {.last_wanted = 100, .drawn = 101, .queued_at = 95, .bytes = POSTER}, /* on screen */
        {.last_wanted = 69, .drawn = 70, .queued_at = 60, .bytes = POSTER},   /* 31 frames unwanted */
        {.last_wanted = 97, .drawn = 0, .queued_at = 96, .bytes = POSTER},    /* prefetched, 3 frames out of the window */
        {.last_wanted = 98, .drawn = 0, .queued_at = 96, .bytes = POSTER},    /* prefetched, 2 frames out: stays */
        {.last_wanted = 97, .drawn = 97, .queued_at = 96, .bytes = POSTER},   /* was on screen: the 30-frame rule */
        {.last_wanted = 10, .drawn = 11, .queued_at = 9, .bytes = POSTER, .pinned = true}, /* under the film */
    };
    PTRS(w, a);
    bs_texsched_prune v[6];
    CHECK_INT(bs_texsched_prune_waiting(w, 6, 100, true, 6 * POSTER, 48 * MB, v), 2);
    CHECK_INT(v[0], BS_TEXSCHED_KEEP);
    CHECK_INT(v[1], BS_TEXSCHED_DROP_STALE);
    CHECK_INT(v[2], BS_TEXSCHED_DROP_LEFT_WINDOW);
    CHECK_INT(v[3], BS_TEXSCHED_KEEP);
    CHECK_INT(v[4], BS_TEXSCHED_KEEP);
    CHECK_INT(v[5], BS_TEXSCHED_KEEP);
    /* The fixed margin has no window rule. */
    CHECK_INT(bs_texsched_prune_waiting(w, 6, 100, false, 6 * POSTER, 48 * MB, v), 1);
    CHECK_INT(v[2], BS_TEXSCHED_KEEP);
    /* Over the cap: the least wanted of what is left goes, pinned or not. */
    CHECK_INT(bs_texsched_prune_waiting(w, 6, 100, true, 6 * POSTER, 2 * POSTER + 10, v), 4);
    CHECK_INT(v[3], BS_TEXSCHED_DROP_OVER_CAP); /* never drawn */
    CHECK_INT(v[5], BS_TEXSCHED_DROP_OVER_CAP); /* drawn longest ago */
    CHECK_INT(v[4], BS_TEXSCHED_KEEP);
    CHECK_INT(v[0], BS_TEXSCHED_KEEP);
}

/* ---- What leaves the GPU ---- */

static void test_under_the_cap_nothing_is_evicted(void)
{
    item a[] = {{.last_wanted = 1, .bytes = MB}, {.last_wanted = 2, .bytes = MB}};
    PTRS(r, a);
    size_t drop[2], win = 9;
    CHECK_INT(bs_texsched_evict(r, 2, 100, true, 60, 2 * MB, 2 * MB, drop, &win), 0);
    CHECK_INT(win, 0);
}

static void test_over_the_cap_the_least_lately_wanted_go_first(void)
{
    item a[] = {
        {.last_wanted = 100, .drawn = 101, .bytes = MB}, /* this frame */
        {.last_wanted = 99, .drawn = 100, .bytes = MB},  /* the last frame: stays */
        {.last_wanted = 40, .bytes = MB},
        {.last_wanted = 20, .bytes = MB},
        {.last_wanted = 5, .bytes = MB, .pinned = true}, /* under the film: stays */
        {.last_wanted = 20, .bytes = MB},
    };
    PTRS(r, a);
    size_t drop[6], win = 0;
    /* 6 MB resident, 4 MB cap: two go. */
    CHECK_INT(bs_texsched_evict(r, 6, 100, false, 60, 6 * MB, 4 * MB, drop, &win), 2);
    CHECK_INT(drop[0], 3); /* equally old: as listed */
    CHECK_INT(drop[1], 5);
    /* 1 MB cap: all that may go, and it stays over. */
    CHECK_INT(bs_texsched_evict(r, 6, 100, false, 60, 6 * MB, 1 * MB, drop, &win), 3);
    CHECK_INT(drop[2], 2);
    CHECK_INT(win, 0);
}

static void test_direction_aware_the_window_never_holds_more_than_the_cap(void)
{
    /* Everything was asked for this frame (a wide prefetch window), and it
     * is over the cap: prefetched art not drawn in the last second goes,
     * farthest first. */
    item a[] = {
        {.last_wanted = 100, .drawn = 101, .rank = 0, .bytes = MB}, /* on screen */
        {.last_wanted = 100, .drawn = 0, .rank = 5, .bytes = MB},
        {.last_wanted = 100, .drawn = 0, .rank = 9, .bytes = MB},  /* the farthest */
        {.last_wanted = 100, .drawn = 80, .rank = 7, .bytes = MB}, /* on screen 21 frames ago: recent */
        {.last_wanted = 99, .drawn = 0, .rank = 2, .bytes = MB},   /* asked for longer ago */
    };
    PTRS(r, a);
    size_t drop[5], win = 0;
    CHECK_INT(bs_texsched_evict(r, 5, 100, true, 60, 5 * MB, 3 * MB, drop, &win), 2);
    CHECK_INT(win, 2);
    CHECK_INT(drop[0], 4);
    CHECK_INT(drop[1], 2);
    /* The fixed margin leaves it over rather than drop art wanted now. */
    CHECK_INT(bs_texsched_evict(r, 5, 100, false, 60, 5 * MB, 3 * MB, drop, &win), 0);
}

static void test_a_prefetch_makes_room_only_from_art_nobody_wanted_lately(void)
{
    item a[] = {
        {.last_wanted = 100, .bytes = MB},
        {.last_wanted = 41, .bytes = MB}, /* 59 frames ago: recent */
        {.last_wanted = 39, .bytes = MB},
        {.last_wanted = 10, .bytes = MB},
        {.last_wanted = 5, .bytes = MB, .pinned = true},
    };
    PTRS(r, a);
    size_t drop[5];
    CHECK_INT(bs_texsched_make_room(r, 5, 100, 60, 1, drop), 1);
    CHECK_INT(drop[0], 3);
    CHECK_INT(bs_texsched_make_room(r, 5, 100, 60, 10 * MB, drop), 2); /* all there is */
    CHECK_INT(drop[1], 2);
    CHECK_INT(bs_texsched_make_room(r, 2, 100, 60, MB, drop), 0); /* nothing old: the caller waits */
}

/* ---- UR-5 ---- */

static void test_ur5_a_load_fitted_to_a_smaller_framebuffer_loads_again(void)
{
    /* A poster asked for in a 1280x720 window; F goes fullscreen at 4K
     * while it decodes. */
    int w, h;
    bs_fit_decoded_size(BS_FIT_CARD, 480, 720, 1280, 720, true, &w, &h);
    CHECK_INT(w, 180);
    bool small = bs_fit_too_small(BS_FIT_CARD, 480, 720, w < 480, w, 3840, 2160);
    CHECK(small);
    CHECK_INT(bs_texsched_accept(false, true, false, small), BS_TEXSCHED_AGAIN);
    CHECK_INT(bs_texsched_accept(true, false, false, small), BS_TEXSCHED_AGAIN); /* the upload thread's too */
    /* Fitted to this framebuffer, or bigger: it is kept. */
    CHECK(!bs_fit_too_small(BS_FIT_CARD, 480, 720, true, 180, 1280, 720));
    CHECK(!bs_fit_too_small(BS_FIT_CARD, 480, 720, true, 240, 1280, 720));
    CHECK(!bs_fit_too_small(BS_FIT_CARD, 480, 720, false, 480, 3840, 2160));
    CHECK_INT(bs_texsched_accept(false, true, false, false), BS_TEXSCHED_DECODED);
    CHECK_INT(bs_texsched_accept(true, false, false, false), BS_TEXSCHED_READY);
    /* No file: a placeholder until art_ready, unless that came while it loaded. */
    CHECK_INT(bs_texsched_accept(false, false, false, false), BS_TEXSCHED_MISSING);
    CHECK_INT(bs_texsched_accept(false, false, true, false), BS_TEXSCHED_AGAIN);
}

int main(void)
{
    RUN(test_a_visible_ask_after_a_prefetch_in_one_frame_still_loads_as_visible);
    RUN(test_a_card_drawn_without_art_holds_prefetches_back_not_visible_loads);
    RUN(test_ur19_a_card_on_screen_goes_to_the_loaders_before_art_only_asked_for);
    RUN(test_queued_loads_nobody_asked_for_this_frame_are_cancelled);
    RUN(test_a_visible_load_goes_ahead_of_every_queued_prefetch);
    RUN(test_prefetches_use_what_is_left_of_the_caps);
    RUN(test_near_the_resident_cap_old_art_is_asked_to_go_a_batch_at_a_time);
    RUN(test_prefetches_start_while_slots_and_room_last);
    RUN(test_art_on_screen_uploads_before_prefetched_art);
    RUN(test_ur4_a_prefetch_waits_for_room_and_no_pump_can_change_that);
    RUN(test_ur4_a_prefetch_bigger_than_the_average_it_was_let_in_by);
    RUN(test_ur4_storage_costlier_than_the_budget_is_spaced_by_drawn_frames);
    RUN(test_cheap_storage_is_made_first_or_later_when_it_fits);
    RUN(test_decoded_art_is_dropped_stale_out_of_the_window_or_over_the_cap);
    RUN(test_under_the_cap_nothing_is_evicted);
    RUN(test_over_the_cap_the_least_lately_wanted_go_first);
    RUN(test_direction_aware_the_window_never_holds_more_than_the_cap);
    RUN(test_a_prefetch_makes_room_only_from_art_nobody_wanted_lately);
    RUN(test_ur5_a_load_fitted_to_a_smaller_framebuffer_loads_again);
    return test_report();
}
