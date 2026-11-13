/*
 * Ticket 63: at rest the focus ring sits exactly on one card. The core
 * moves focus (keys and their repeat, the pad, the wheel, the pointer, the
 * rail and Search) on the fake clock; the Movies grid's motion
 * (ui/grid_motion.h, what screens/movies_grid.c draws the ring and the
 * cards from) follows every new Screen Model the way the renderer does,
 * at a display's frame rate. Once input stops and every tween has ended,
 * the ring's rect must equal the focused card's rect exactly and the
 * scroll must be on the row grid (or at the clamp that keeps the last row
 * at the bottom of the view).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "../test.h"
#include "core/pad_mapper.h"
#include "core/screens/poster_grid.h"
#include "series_helpers.h"
#include "ui/grid_motion.h"

/* ---- The renderer's side, simulated ----------------------------------------------------- */

typedef struct sim {
    test_env *env;
    bs_core *core;
    bs_grid_motion gm;
    bool have;
    uint64_t revision;
    int kind, depth; /* the content screen last seen (renderer.c's `entered`) */
    double frame_ms; /* the display's frame period */
    double next_frame;
    int frames;      /* frames drawn while the grid was up */
} sim;

static double now_ms(const sim *s) { return (double)s->env->clock.monotonic_ms; }

static const bs_model_section *the_grid(const bs_screen_model *m, int *focus)
{
    const bs_model_section *g = bs_model_find_section(m, BS_SECTION_GRID);
    *focus = -1;
    if (g && m->focus.section >= 0 && &m->sections[m->focus.section] == g)
        *focus = m->focus.item;
    return g;
}

/* bs_renderer_update: a new revision goes to the painter on top, with
 * `entered` when the content screen changed. */
static void sync_model(sim *s)
{
    const bs_screen_model *m = model(s->core);
    if (s->have && m->revision == s->revision)
        return;
    s->have = true;
    s->revision = m->revision;
    const bs_model_screen *content = bs_model_content(m);
    if (!content) {
        s->kind = -1;
        return;
    }
    bool entered = (int)content->kind != s->kind || m->content_screen != s->depth;
    s->kind = (int)content->kind;
    s->depth = m->content_screen;
    if (content->kind != BS_SCREEN_movies_grid)
        return;
    int focus;
    const bs_model_section *g = the_grid(m, &focus);
    bs_grid_motion_update(&s->gm, g ? g->columns : 0, focus, g ? (int)g->item_count : 0, now_ms(s), entered,
                          m->focus_by_pointer);
}

/* Time passes a millisecond at a time: the core's deadlines (the key
 * repeat) fire, and a frame takes the latest model every frame_ms. */
static void run_for(sim *s, int ms)
{
    for (int i = 0; i < ms; i++) {
        fake_clock_advance(&s->env->clock, 1);
        int64_t dl = bs_core_next_deadline_ms(s->core);
        if (dl >= 0 && s->env->clock.monotonic_ms >= dl)
            bs_core_tick(s->core);
        if (now_ms(s) >= s->next_frame) {
            s->next_frame += s->frame_ms;
            sync_model(s);
            if (s->kind == BS_SCREEN_movies_grid)
                s->frames++;
        }
    }
}

/* An input: the loop updates the renderer right after it. */
static void input_done(sim *s) { sync_model(s); }

static void tap(sim *s, bs_action a)
{
    bs_core_on_action(s->core, &(bs_action_event){.action = a, .phase = BS_ACTION_PRESS});
    bs_core_on_action(s->core, &(bs_action_event){.action = a, .phase = BS_ACTION_RELEASE});
    input_done(s);
}

static void dpad(sim *s, int button, bool down)
{
    bs_core_on_pad(s->core, &(bs_raw_pad){.kind = BS_RAW_PAD_BUTTON, .pad = 1, .control = button, .down = down});
    input_done(s);
}

static int grid_section(sim *s)
{
    const bs_model_section *g = bs_model_find_section(model(s->core), BS_SECTION_GRID);
    return g ? (int)(g - model(s->core)->sections) : -1;
}

static void wheel(sim *s, int item, float notches)
{
    bs_core_on_mouse(s->core, &(bs_raw_mouse){.kind = BS_MOUSE_WHEEL,
                                              .target = {.section = grid_section(s), .item = item},
                                              .wheel_y = notches});
    input_done(s);
}

static void hover(sim *s, int item)
{
    bs_core_on_mouse(s->core, &(bs_raw_mouse){.kind = BS_MOUSE_MOVED,
                                              .target = {.section = grid_section(s), .item = item}});
    input_done(s);
}

/* `count` Movies over a fake Radarr, on the Movies grid. */
static void start(sim *s, size_t count, double frame_ms)
{
    *s = (sim){.env = test_env_new(), .kind = -1, .frame_ms = frame_ms};
    char *toml = bs_xasprintf("%s[[path_map]]\nfrom = \"/movies\"\nto = \"%s\"\n", test_minimal_config,
                              s->env->share_dir);
    test_env_load_config(s->env, toml);
    free(toml);
    test_env_write(s->env, "share/x.mkv", "not really a video", 0644);
    fake_movie *movies = bs_xcalloc(count, sizeof *movies);
    char **titles = bs_xcalloc(count, sizeof *titles);
    for (size_t i = 0; i < count; i++) {
        titles[i] = bs_xasprintf("%c Movie %03zu", "ACFM"[i * 4 / count], i + 1);
        movies[i] = (fake_movie){.tmdb = 1000 + (long long)i, .title = titles[i], .year = 2000,
                                 .file = "/movies/x.mkv", .date_added = "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&s->env->http, movies, count);
    for (size_t i = 0; i < count; i++)
        free(titles[i]);
    free(titles);
    free(movies);
    s->core = test_env_start(s->env);
    bs_core_tick(s->core);
    test_open_section(s->core, BS_RAIL_MOVIES);
    s->next_frame = now_ms(s);
    input_done(s);
}

static void stop(sim *s) { test_env_free(s->env); }

/* ---- The settled state ------------------------------------------------------------------ */

/* Input has stopped: once every tween has ended, the ring is exactly on
 * the focused card and the scroll is on the row grid. */
#define CHECK_SETTLED(s, what) check_settled((s), (what), __FILE__, __LINE__)
static void check_settled(sim *s, const char *what, const char *file, int line)
{
    run_for(s, (int)BS_FOCUS_SLIDE_MS + 200);
    double now = now_ms(s);
    const bs_screen_model *m = model(s->core);
    int focus;
    const bs_model_section *g = the_grid(m, &focus);
    CHECK_AT(s->kind == BS_SCREEN_movies_grid && g && focus >= 0, file, line, "%s: focus is not on the grid", what);
    if (!g || focus < 0)
        return;
    int count = (int)g->item_count;
    const bs_grid_layout *L = &s->gm.layout;
    CHECK_AT(bs_grid_motion_end(&s->gm, now) < 0, file, line, "%s: still moving at rest", what);
    float scroll = bs_grid_motion_scroll(&s->gm, now);
    bs_rect card = bs_grid_cell(L, focus);
    card.y -= scroll;
    bs_rect ring = bs_grid_motion_ring(&s->gm, now);
    CHECK_AT(ring.x == card.x && ring.y == card.y && ring.w == card.w && ring.h == card.h, file, line,
             "%s: the ring rests at (%.3f, %.3f %.3fx%.3f), card %d is at (%.3f, %.3f %.3fx%.3f)", what,
             (double)ring.x, (double)ring.y, (double)ring.w, (double)ring.h, focus, (double)card.x, (double)card.y,
             (double)card.w, (double)card.h);
    if (m->focus_by_pointer) {
        /* US-2: focus last moved by the pointer. The grid rests where the
         * pointer rule leaves it (it would not move again), which may be
         * between rows, with the focused row wholly in view. */
        float want = bs_grid_scroll_for_pointer(L, focus, count, scroll);
        CHECK_AT(scroll == want, file, line, "%s: pointer scroll %.3f, want %.3f", what, (double)scroll, (double)want);
        float row_top = (float)(focus / L->columns) * bs_grid_row_pitch(L) - scroll;
        CHECK_AT(row_top >= -1e-3f && row_top + L->card_h <= L->view_bottom - L->top + 1e-3f, file, line,
                 "%s: the hovered row is not wholly in view (%.3f)", what, (double)row_top);
        return;
    }
    float want = bs_grid_scroll_for_focus(L, focus, count);
    CHECK_AT(scroll == want, file, line, "%s: scroll %.3f, want %.3f", what, (double)scroll, (double)want);
    /* On the row grid: a whole number of rows, or the clamp that puts the
     * last row's bottom at the bottom of the view. */
    float pitch = bs_grid_row_pitch(L);
    int rows = (count + L->columns - 1) / L->columns;
    float clamp = (float)rows * pitch - L->gap_y - (L->view_bottom - L->top);
    float k = floorf(scroll / pitch + 0.5f);
    CHECK_AT(scroll == k * pitch || scroll == clamp, file, line, "%s: scroll %.3f is off the row grid (pitch %.3f)",
             what, (double)scroll, (double)pitch);
}

/* ---- Keyboard and pad -------------------------------------------------------------------- */

static void test_taps_settle_on_a_card_however_fast(void)
{
    static const int gaps[] = {0, 1, 8, 16, 30, 60, 90, 119, 120, 121, 200};
    for (size_t i = 0; i < sizeof gaps / sizeof gaps[0]; i++) {
        sim s;
        start(&s, 300, 1000.0 / 60);
        for (int k = 0; k < 6; k++) {
            tap(&s, BS_ACTION_DOWN);
            run_for(&s, gaps[i]);
        }
        CHECK_SETTLED(&s, "Down x6");
        tap(&s, BS_ACTION_RIGHT);
        run_for(&s, gaps[i]);
        tap(&s, BS_ACTION_UP);
        run_for(&s, gaps[i]);
        tap(&s, BS_ACTION_UP);
        CHECK_SETTLED(&s, "Right, Up, Up");
        stop(&s);
    }
}

static void test_a_direction_change_mid_slide_settles_on_a_card(void)
{
    for (int at = 1; at < (int)BS_FOCUS_SLIDE_MS; at += 7) {
        sim s;
        start(&s, 300, 1000.0 / 60);
        tap(&s, BS_ACTION_DOWN);
        tap(&s, BS_ACTION_DOWN);
        run_for(&s, at);
        tap(&s, BS_ACTION_UP); /* retargeted mid-flight */
        run_for(&s, at / 2);
        tap(&s, BS_ACTION_DOWN);
        run_for(&s, at / 3);
        tap(&s, BS_ACTION_LEFT); /* nothing left of column 0: no move */
        tap(&s, BS_ACTION_RIGHT);
        CHECK_SETTLED(&s, "Down, Down, Up, Down, Right mid-slide");
        stop(&s);
    }
}

static void test_a_held_key_that_stops_mid_slide_settles_on_a_card(void)
{
    /* 400 ms, then the repeat every 125 ms (the Input Mapper's): released
     * at every point of a slide. */
    for (int held = 380; held < 1000; held += 37) {
        sim s;
        start(&s, 300, 1000.0 / 60);
        dpad(&s, BS_PAD_DPAD_DOWN, true);
        run_for(&s, held);
        dpad(&s, BS_PAD_DPAD_DOWN, false);
        CHECK_SETTLED(&s, "Down held");
        dpad(&s, BS_PAD_DPAD_UP, true);
        run_for(&s, held / 2);
        dpad(&s, BS_PAD_DPAD_UP, false);
        CHECK_SETTLED(&s, "Up held");
        stop(&s);
    }
}

static void test_paging_and_the_ends_settle_on_a_card(void)
{
    sim s;
    start(&s, 300, 1000.0 / 60);
    for (int k = 0; k < 20; k++) {
        tap(&s, BS_ACTION_PAGE_DOWN);
        run_for(&s, 20);
    }
    CHECK_SETTLED(&s, "Page Down to the end"); /* the last row: the clamp */
    tap(&s, BS_ACTION_UP);
    run_for(&s, 40);
    tap(&s, BS_ACTION_UP);
    CHECK_SETTLED(&s, "up from the end");
    for (int k = 0; k < 20; k++) {
        tap(&s, BS_ACTION_PAGE_UP);
        run_for(&s, 50);
    }
    CHECK_SETTLED(&s, "Page Up to the top");
    stop(&s);
}

/* ---- The wheel and the pointer ---------------------------------------------------------------- */

static void test_the_wheel_settles_on_a_card(void)
{
    static const float bursts[][4] = {
        {-1, -1, -1, 0}, {-3, 2, 0, 0}, {-0.4f, -0.4f, -0.4f, 0.3f}, {-10, 0, 0, 0}, {-2, 1, -1, 1}, {0.25f, -0.5f, -0.75f, 0},
    };
    static const int gaps[] = {0, 10, 45, 130};
    for (size_t b = 0; b < sizeof bursts / sizeof bursts[0]; b++) {
        for (size_t g = 0; g < sizeof gaps / sizeof gaps[0]; g++) {
            sim s;
            start(&s, 300, 1000.0 / 60);
            tap(&s, BS_ACTION_DOWN);
            run_for(&s, 30);
            for (int k = 0; k < 4; k++) {
                if (bursts[b][k] != 0)
                    wheel(&s, 9, bursts[b][k]);
                run_for(&s, gaps[g]);
            }
            char what[64];
            snprintf(what, sizeof what, "wheel burst %zu, gap %d", b, gaps[g]);
            CHECK_SETTLED(&s, what);
            stop(&s);
        }
    }
}

static void test_the_pointer_mid_slide_settles_on_a_card(void)
{
    sim s;
    start(&s, 300, 1000.0 / 60);
    tap(&s, BS_ACTION_DOWN);
    tap(&s, BS_ACTION_DOWN);
    run_for(&s, 50);
    hover(&s, 16); /* the card slid under a still pointer, then it moved */
    run_for(&s, 20);
    wheel(&s, 16, -1);
    run_for(&s, 30);
    hover(&s, 30);
    run_for(&s, 5);
    wheel(&s, 30, 2);
    CHECK_SETTLED(&s, "hover and wheel mid-slide");
    stop(&s);
}

/* ---- Focus from elsewhere, frame rates, resize ----------------------------------------------- */

static void test_focus_back_from_the_rail_and_search_settles_on_a_card(void)
{
    sim s;
    start(&s, 300, 1000.0 / 60);
    tap(&s, BS_ACTION_DOWN);
    tap(&s, BS_ACTION_DOWN);
    tap(&s, BS_ACTION_DOWN);
    run_for(&s, 40);
    tap(&s, BS_ACTION_LEFT); /* to the rail, mid-slide */
    run_for(&s, 30);
    CHECK(model(s.core)->rail.focused);
    tap(&s, BS_ACTION_RIGHT);
    CHECK_SETTLED(&s, "back from the rail mid-slide");
    tap(&s, BS_ACTION_DOWN);
    run_for(&s, 20);
    test_open_section(s.core, BS_RAIL_SEARCH);
    input_done(&s);
    run_for(&s, 50);
    test_open_section(s.core, BS_RAIL_MOVIES);
    input_done(&s);
    tap(&s, BS_ACTION_DOWN);
    tap(&s, BS_ACTION_DOWN);
    CHECK_SETTLED(&s, "Search, then the Movies grid again");
    stop(&s);
}

static void test_any_frame_rate_settles_on_a_card(void)
{
    /* 24, 50, 60 and 144 Hz, and a stalled output that draws twice a second. */
    static const double periods[] = {1000.0 / 24, 20, 1000.0 / 60, 1000.0 / 144, 500};
    for (size_t i = 0; i < sizeof periods / sizeof periods[0]; i++) {
        sim s;
        start(&s, 300, periods[i]);
        for (int k = 0; k < 9; k++) {
            tap(&s, k % 4 == 3 ? BS_ACTION_UP : BS_ACTION_DOWN);
            run_for(&s, 23 * k % 70);
        }
        CHECK_SETTLED(&s, "a run of moves");
        stop(&s);
    }
}

/* A resize changes only the canvas's fit to the window (grid_layout.h):
 * the motion is in canvas units, so the ring and the card land on the
 * same pixels at any size, a size changed mid-slide included. */
static void test_a_resize_mid_slide_settles_on_a_card(void)
{
    static const int sizes[][2] = {{1920, 1080}, {1280, 720}, {3840, 2160}, {1600, 1200}, {1000, 900}};
    sim s;
    start(&s, 300, 1000.0 / 60);
    tap(&s, BS_ACTION_DOWN);
    tap(&s, BS_ACTION_DOWN);
    run_for(&s, 40);
    tap(&s, BS_ACTION_UP); /* the window is resized now: nothing in the motion changes */
    CHECK_SETTLED(&s, "resized mid-slide");
    double now = now_ms(&s);
    int focus;
    the_grid(model(s.core), &focus);
    bs_rect card = bs_grid_cell(&s.gm.layout, focus);
    card.y -= bs_grid_motion_scroll(&s.gm, now);
    bs_rect ring = bs_grid_motion_ring(&s.gm, now);
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        bs_view w = bs_view_fit(sizes[i][0], sizes[i][1]);
        CHECK(ring.x * w.scale + w.off_x == card.x * w.scale + w.off_x);
        CHECK(ring.y * w.scale + w.off_y == card.y * w.scale + w.off_y);
    }
    stop(&s);
}

/* ---- Everything at once ----------------------------------------------------------------------- */

static void test_random_input_always_settles_on_a_card(void)
{
    srand(63);
    for (int run = 0; run < 12; run++) {
        sim s;
        start(&s, 120 + 37 * run, run % 3 == 0 ? 1000.0 / 24 : run % 3 == 1 ? 1000.0 / 60 : 1000.0 / 144);
        for (int k = 0; k < 40; k++) {
            int r = rand() % 10;
            if (r < 4)
                tap(&s, (bs_action[]){BS_ACTION_DOWN, BS_ACTION_UP, BS_ACTION_LEFT, BS_ACTION_RIGHT}[rand() % 4]);
            else if (r < 5)
                tap(&s, rand() % 2 ? BS_ACTION_PAGE_DOWN : BS_ACTION_PAGE_UP);
            else if (r < 8)
                wheel(&s, rand() % 21, (float)(rand() % 9 - 4) / 2.0f);
            else if (r < 9)
                hover(&s, rand() % 21);
            else {
                dpad(&s, BS_PAD_DPAD_DOWN, true);
                run_for(&s, 300 + rand() % 400);
                dpad(&s, BS_PAD_DPAD_DOWN, false);
            }
            if (model(s.core)->rail.focused)
                tap(&s, BS_ACTION_RIGHT); /* back to the grid */
            run_for(&s, rand() % 150);
        }
        if (model(s.core)->rail.focused)
            tap(&s, BS_ACTION_RIGHT);
        int focus;
        the_grid(model(s.core), &focus);
        if (focus < 0) /* on the header or the letter strip: back down to a card */
            tap(&s, BS_ACTION_DOWN);
        the_grid(model(s.core), &focus);
        if (focus < 0)
            tap(&s, BS_ACTION_LEFT);
        char what[32];
        snprintf(what, sizeof what, "random run %d", run);
        CHECK_SETTLED(&s, what);
        stop(&s);
    }
}

int main(void)
{
    RUN(test_taps_settle_on_a_card_however_fast);
    RUN(test_a_direction_change_mid_slide_settles_on_a_card);
    RUN(test_a_held_key_that_stops_mid_slide_settles_on_a_card);
    RUN(test_paging_and_the_ends_settle_on_a_card);
    RUN(test_the_wheel_settles_on_a_card);
    RUN(test_the_pointer_mid_slide_settles_on_a_card);
    RUN(test_focus_back_from_the_rail_and_search_settles_on_a_card);
    RUN(test_any_frame_rate_settles_on_a_card);
    RUN(test_a_resize_mid_slide_settles_on_a_card);
    RUN(test_random_input_always_settles_on_a_card);
    return test_report();
}
