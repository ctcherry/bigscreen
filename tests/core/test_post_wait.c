/* After the frame-callback wait (ticket 168): a held key's repeat that
 * falls due during the wait rebuilds the Screen Model at the next pass,
 * after the swap, while a first press during the wait still reaches the
 * frame about to be drawn. Driven through bs_core and loop_rules'
 * bs_loop_after_wait / bs_loop_update_after_wait as loop.c calls them;
 * the window, the swap and the pacer are left out (no SDL). */
#include "../test.h"
#include "core/tunables.h"
#include "core/util.h"
#include "harness.h"
#include "ui/loop_rules.h"

static void key(bs_core *core, const char *name, int code, bool down)
{
    bs_core_on_key(core, &(bs_raw_key){name, code, down, NULL, false});
}

static bs_core *start_with_movies(test_env *env)
{
    test_env_load_config(env, test_minimal_config);
    fake_movie movies[12];
    char titles[12][16], files[12][32], added[12][32];
    for (int i = 0; i < 12; i++) {
        snprintf(titles[i], sizeof titles[i], "Movie %c", 'A' + i);
        snprintf(files[i], sizeof files[i], "/m/%c.mkv", 'a' + i);
        snprintf(added[i], sizeof added[i], "2026-01-%02dT00:00:00Z", i + 1);
        movies[i] = (fake_movie){.tmdb = 1001 + i, .title = titles[i], .year = 2000 + i, .file = files[i],
                                 .date_added = added[i]};
    }
    fake_radarr_serve_movies(&env->http, movies, 12);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core; /* first launch: Home, the rail focused on its first entry */
}

static uint64_t rev(bs_core *core) { return bs_core_model(core)->revision; }

/* Where focus is, as one number: the rail's entry, or section and item. */
static int at(bs_core *core)
{
    const bs_screen_model *m = bs_core_model(core);
    return m->rail.focused ? 100000 + m->rail.focus_entry : m->focus.section * 1000 + m->focus.item;
}

static bool due(test_env *env, bs_core *core)
{
    int64_t dl = bs_core_next_deadline_ms(core);
    return dl >= 0 && env->clock.monotonic_ms >= dl;
}

/* One pass as loop.c runs it: its tick if due, then the wait for the
 * frame callback (`wait_ms` of clock), during which `during` may deliver
 * input, then what follows the wait. Returns the revision the frame is
 * drawn with. */
static uint64_t pass(test_env *env, bs_core *core, int64_t wait_ms, void (*during)(bs_core *))
{
    if (due(env, core))
        bs_core_tick(core);
    fake_clock_advance(&env->clock, wait_ms);
    bs_loop_post_wait pw = bs_loop_after_wait((double)wait_ms, due(env, core));
    if (pw.poll) {
        uint64_t before = rev(core);
        if (during)
            during(core);
        (void)bs_loop_update_after_wait(true, true, before, rev(core));
    }
    if (pw.tick)
        bs_core_tick(core);
    return rev(core); /* the frame; the swap follows */
}

static void test_a_held_keys_repeat_due_during_the_wait_rebuilds_after_the_swap(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env);
    key(core, "Down", 108, true); /* held: the first press moves at once */
    int focus = at(core);
    /* Up to 10 ms before the first repeat, then a frame whose wait spans it. */
    fake_clock_advance(&env->clock, BS_REPEAT_DELAY_MS - 10);
    uint64_t before = rev(core);
    uint64_t drawn = pass(env, core, 16, NULL);
    CHECK(due(env, core));            /* the repeat is due ... */
    CHECK(drawn == before);           /* ... but this frame draws the model as it was */
    CHECK_INT(at(core), focus);
    /* The next pass, after the swap: the repeat runs and the model moves. */
    drawn = pass(env, core, 1, NULL);
    CHECK(drawn != before);
    CHECK(at(core) != focus);
    key(core, "Down", 108, false);
    test_env_free(env);
}

static void press_down(bs_core *core)
{
    key(core, "Down", 108, true);
    key(core, "Down", 108, false);
}

static void test_a_first_press_during_the_wait_is_in_the_frame(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env);
    int focus = at(core);
    uint64_t before = rev(core);
    uint64_t drawn = pass(env, core, 16, press_down);
    CHECK(drawn != before);
    CHECK(at(core) != focus);
    test_env_free(env);
}

int main(void)
{
    RUN(test_a_held_keys_repeat_due_during_the_wait_rebuilds_after_the_swap);
    RUN(test_a_first_press_during_the_wait_is_in_the_frame);
    return test_report();
}
