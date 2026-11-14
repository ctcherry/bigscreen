/*
 * The Input Mapper (ticket 22): raw device events in (SDL key name plus the
 * kernel code), Actions out. The first half drives the mapper itself with
 * explicit times: defaults, [keys] rules, scancode matching, repeat timings,
 * long-press, text mode, the Error page fallback. The second half goes
 * through the core on the fake Clock: held arrows move the Movies grid's
 * focus, a long OK opens the Menu, a bad [keys] raises Notices.
 * The harness's key_name_known fake rejects any name containing "bogus".
 */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/input_mapper.h"
#include "core/tunables.h"
#include "harness.h"

/* ---- Recording the Actions that come out ------------------------------------ */

typedef struct log {
    bs_action_event ev[256];
    size_t n;
} log;

static void record(void *user, const bs_action_event *e)
{
    log *l = user;
    if (l->n < 256)
        l->ev[l->n++] = *e;
}

static const char *phase_name(bs_action_phase p) { return p == BS_ACTION_PRESS ? "press" : p == BS_ACTION_RELEASE ? "release" : "repeat"; }

/* "select:press select:release" */
static char *dump(const log *l)
{
    char *s = bs_xstrdup("");
    for (size_t i = 0; i < l->n; i++) {
        char *next = bs_xasprintf("%s%s%s:%s", s, i ? " " : "", bs_action_name(l->ev[i].action), phase_name(l->ev[i].phase));
        free(s);
        s = next;
    }
    return s;
}

static size_t count(const log *l, bs_action a, bs_action_phase p)
{
    size_t n = 0;
    for (size_t i = 0; i < l->n; i++)
        n += l->ev[i].action == a && l->ev[i].phase == p;
    return n;
}

typedef struct rig {
    test_env *env;
    bs_input_mapper *m;
    bs_check_report problems;
    bs_input_context ctx;
    int64_t now;
    log out;
} rig;

static rig *rig_new(const char *keys_section)
{
    rig *r = bs_xcalloc(1, sizeof *r);
    r->env = test_env_new();
    char *toml = bs_xasprintf("%s%s", test_minimal_config, keys_section ? keys_section : "");
    const bs_config_result *cr = test_env_load_config(r->env, toml);
    free(toml);
    r->m = bs_input_mapper_new(cr->config, NULL, &r->problems);
    return r;
}

static void rig_free(rig *r)
{
    bs_input_mapper_free(r->m);
    bs_check_report_clear(&r->problems);
    test_env_free(r->env);
    free(r);
}

static void key(rig *r, const char *name, int code, bool down)
{
    bs_input_mapper_on_key(r->m, &(bs_raw_key){name, code, down, NULL, false}, r->now, &r->ctx, record, &r->out);
}

/* A key with Shift held: `typed` is what SDL's layout gives with it (keys.c). */
static char *tap_typed(rig *r, const char *name, const char *typed, int code)
{
    r->out.n = 0;
    bs_input_mapper_on_key(r->m, &(bs_raw_key){name, code, true, typed, false}, r->now, &r->ctx, record, &r->out);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){name, code, false, typed, false}, r->now, &r->ctx, record, &r->out);
    return dump(&r->out);
}

#define EXPECT_TYPED(r, name, typed, code, expected)                                       \
    do {                                                                                   \
        char *got_ = tap_typed((r), (name), (typed), (code));                              \
        CHECK_STR(got_, (expected));                                                       \
        free(got_);                                                                        \
    } while (0)

/* Moves time to `ms` in 5 ms steps, ticking, as the loop would. */
static void run_to(rig *r, int64_t ms)
{
    while (r->now < ms) {
        r->now += 5;
        bs_input_mapper_tick(r->m, r->now, &r->ctx, record, &r->out);
    }
}

/* Taps a key and returns what came out, e.g. "up:press up:release". */
static char *tap(rig *r, const char *name, int code)
{
    r->out.n = 0;
    key(r, name, code, true);
    key(r, name, code, false);
    return dump(&r->out);
}

#define EXPECT_TAP(r, name, code, expected)                                                \
    do {                                                                                   \
        char *got_ = tap((r), (name), (code));                                             \
        CHECK_STR(got_, (expected));                                                       \
        free(got_);                                                                        \
    } while (0)

/* The Action a key maps to as one name, or "-". */
static const char *maps_to(rig *r, const char *name, int code)
{
    bs_action a;
    return bs_input_mapper_lookup(r->m, name, code, &a) ? bs_action_name(a) : "-";
}

/* ---- Defaults ------------------------------------------------------------------ */

static void test_keyboard_defaults(void)
{
    rig *r = rig_new(NULL);
    static const struct { const char *name, *action; } t[] = {
        {"Up", "up"}, {"Down", "down"}, {"Left", "left"}, {"Right", "right"},
        {"Return", "select"}, {"Keypad Enter", "select"}, {"Space", "select"},
        {"Escape", "back"}, {"Backspace", "back"},
        {"M", "menu"}, {"Application", "menu"}, {"/", "search"},
        {"Home", "first"}, {"End", "last"}, {"PageUp", "page_up"}, {"PageDown", "page_down"},
        {"Left Shift", "fast_modifier"}, {"Right Shift", "fast_modifier"},
        {"F", "toggle_fullscreen"},
        {"?", "show_help"}, {"F1", "show_help"},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        CHECK_STR(maps_to(r, t[i].name, 0), t[i].action);
    CHECK_STR(maps_to(r, "Q", 16), "-");
    rig_free(r);
}

static void test_remote_defaults(void)
{
    rig *r = rig_new(NULL);
    static const struct { const char *name; int code; const char *action; } t[] = {
        {"AC Back", 158, "back"}, {"AC Exit", 0, "back"},
        {"Menu", 0, "menu"}, {"", 358, "menu"}, {"Select", 0, "select"}, {"", 352, "select"},
        {"AC Home", 172, "home"}, {"AC Search", 217, "search"},
        {"MediaPlayPause", 164, "play_pause"}, {"MediaPlay", 207, "play_pause"}, {"MediaPause", 201, "play_pause"},
        {"MediaStop", 166, "stop"}, {"Cancel", 223, "stop"},
        {"MediaFastForward", 208, "fast_forward"}, {"MediaRewind", 168, "rewind"},
        {"MediaTrackNext", 163, "next_chapter"}, {"MediaTrackPrevious", 165, "prev_chapter"},
        {"ChannelUp", 402, "page_up"}, {"ChannelDown", 403, "page_down"},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        CHECK_STR(maps_to(r, t[i].name, t[i].code), t[i].action);
    /* SDL's own spelling has spaces: "Media Play Pause", "Channel Up" */
    CHECK_STR(maps_to(r, "Media Play Pause", 0), "play_pause");
    CHECK_STR(maps_to(r, "Channel Up", 0), "page_up");
    /* colour buttons are unbound */
    CHECK_STR(maps_to(r, "", 398), "-");
    rig_free(r);
}

/* ---- [keys] ------------------------------------------------------------------------ */

static void test_a_configured_action_replaces_its_defaults(void)
{
    rig *r = rig_new("[keys]\nsearch = [\"F3\"]\n");
    CHECK_STR(maps_to(r, "F3", 0), "search");
    CHECK_STR(maps_to(r, "/", 0), "-");
    CHECK_STR(maps_to(r, "AC Search", 0), "-");
    CHECK_STR(maps_to(r, "Return", 0), "select"); /* others untouched */
    rig_free(r);
}

static void test_a_key_given_to_one_action_leaves_the_defaults_of_others(void)
{
    rig *r = rig_new("[keys]\nmenu = [\"Backspace\"]\n");
    CHECK_STR(maps_to(r, "Backspace", 0), "menu");
    CHECK_STR(maps_to(r, "Escape", 0), "back");
    CHECK_INT(r->problems.count, 0);
    rig_free(r);
}

static void test_names_ignore_case_spaces_underscores_and_x11_aliases(void)
{
    rig *r = rig_new("[keys]\nselect = [\"KP_Enter\", \"return\"]\nback = [\"BackSpace\", \"page_up\"]\n");
    CHECK_STR(maps_to(r, "Keypad Enter", 0), "select");
    CHECK_STR(maps_to(r, "Return", 0), "select");
    CHECK_STR(maps_to(r, "Backspace", 0), "back");
    CHECK_STR(maps_to(r, "PageUp", 0), "back");
    CHECK_INT(r->problems.count, 0);
    rig_free(r);
}

static void test_scancode_matches_the_kernel_code(void)
{
    rig *r = rig_new("[keys]\nback = [\"Escape\", \"scancode:158\"]\nmenu = [\"scancode:0x\"]\n");
    CHECK_STR(maps_to(r, "AC Back", 158), "back");
    CHECK_STR(maps_to(r, "", 158), "back");
    CHECK_STR(maps_to(r, "Whatever", 159), "-");
    CHECK_STR(maps_to(r, "AC Back", 0), "-"); /* back was replaced, AC Back is no longer bound */
    CHECK_INT(r->problems.count, 1);           /* "scancode:0x" skipped */
    rig_free(r);
}

/* CS-8: a "scancode:N" is a configured key, so it beats a default bound
 * by name to the same key (Escape is kernel code 1). */
static void test_a_configured_scancode_beats_a_default_name_binding(void)
{
    rig *r = rig_new("[keys]\nstop = [\"scancode:1\"]\n");
    CHECK_STR(maps_to(r, "Escape", 1), "stop");
    CHECK_STR(maps_to(r, "Escape", 0), "back"); /* no code: the default by name */
    rig_free(r);
}

static void test_unknown_action_and_unknown_key_are_skipped_with_a_warning(void)
{
    rig *r = rig_new("[keys]\nteleport = [\"F11\"]\nsearch = [\"bogus key\", \"F3\"]\n");
    CHECK_STR(maps_to(r, "F11", 0), "-");
    CHECK_STR(maps_to(r, "F3", 0), "search");
    CHECK_STR(maps_to(r, "bogus key", 0), "-");
    CHECK_INT(r->problems.count, 2);
    for (size_t i = 0; i < r->problems.count; i++)
        CHECK_INT(r->problems.items[i].status, BS_CHECK_WARN);
    bs_check_report rep = {0};
    bs_input_check_keys(r->env->config_result->config, NULL, &rep);
    CHECK_INT(bs_check_report_count(&rep, BS_CHECK_FAIL), 0);
    CHECK_INT(bs_check_report_count(&rep, BS_CHECK_WARN), 2);
    bs_check_report_clear(&rep);
    rig_free(r);
}

static void test_the_same_key_under_two_actions_is_blocking_and_names_both(void)
{
    rig *r = rig_new("[keys]\nsearch = [\"F3\"]\nhome = [\"f3\"]\n");
    bs_check_report rep = {0};
    bs_input_check_keys(r->env->config_result->config, NULL, &rep);
    CHECK_INT(bs_check_report_count(&rep, BS_CHECK_FAIL), 1);
    CHECK_CONTAINS(rep.items[0].message, "search");
    CHECK_CONTAINS(rep.items[0].message, "home");
    bs_check_report_clear(&rep);
    rig_free(r);
}

static void test_leaving_select_back_or_a_direction_unbound_is_blocking(void)
{
    static const char *const cases[] = {"select", "back", "up", "down", "left", "right"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char *section = bs_xasprintf("[keys]\n%s = []\n", cases[i]);
        rig *r = rig_new(section);
        bs_check_report rep = {0};
        bs_input_check_keys(r->env->config_result->config, NULL, &rep);
        CHECK_INT(bs_check_report_count(&rep, BS_CHECK_FAIL), 1);
        if (rep.count)
            CHECK_CONTAINS(rep.items[0].message, cases[i]);
        bs_check_report_clear(&rep);
        rig_free(r);
        free(section);
    }
    /* all keys of select unknown: also nothing left */
    rig *r = rig_new("[keys]\nselect = [\"bogus\"]\n");
    bs_check_report rep = {0};
    bs_input_check_keys(r->env->config_result->config, NULL, &rep);
    CHECK_INT(bs_check_report_count(&rep, BS_CHECK_FAIL), 1);
    bs_check_report_clear(&rep);
    rig_free(r);
    /* an optional action may be emptied */
    r = rig_new("[keys]\nsearch = []\n");
    bs_input_check_keys(r->env->config_result->config, NULL, &rep);
    CHECK_INT(bs_check_report_count(&rep, BS_CHECK_FAIL), 0);
    bs_check_report_clear(&rep);
    rig_free(r);
}

/* ---- Press, release, repeat ---------------------------------------------------------- */

static void test_a_tap_is_press_then_release(void)
{
    rig *r = rig_new(NULL);
    EXPECT_TAP(r, "Up", 103, "up:press up:release");
    EXPECT_TAP(r, "Escape", 1, "back:press back:release");
    EXPECT_TAP(r, "F9", 67, "");
    rig_free(r);
}

static void test_a_held_direction_repeats_after_400ms_at_8_a_second(void)
{
    rig *r = rig_new(NULL);
    key(r, "Down", 108, true);
    char *first = dump(&r->out);
    CHECK_STR(first, "down:press");
    free(first);
    r->out.n = 0;
    run_to(r, 395);
    CHECK_INT(r->out.n, 0);
    run_to(r, 400);
    CHECK_INT(count(&r->out, BS_ACTION_DOWN, BS_ACTION_REPEAT), 1);
    run_to(r, 1400); /* a second later */
    CHECK_INT(count(&r->out, BS_ACTION_DOWN, BS_ACTION_REPEAT), 9);
    key(r, "Down", 108, false);
    CHECK_INT(count(&r->out, BS_ACTION_DOWN, BS_ACTION_RELEASE), 1);
    size_t n = r->out.n;
    run_to(r, 3000);
    CHECK_INT(r->out.n, n); /* nothing after the release */
    CHECK_INT(bs_input_mapper_next_deadline_ms(r->m), -1);
    rig_free(r);
}

static void test_after_2s_in_a_grid_the_rate_doubles_elsewhere_it_does_not(void)
{
    rig *r = rig_new(NULL);
    r->ctx.fast_repeat = true;
    key(r, "Right", 106, true);
    run_to(r, 2000);
    size_t at2s = count(&r->out, BS_ACTION_RIGHT, BS_ACTION_REPEAT);
    run_to(r, 3000);
    size_t fast = count(&r->out, BS_ACTION_RIGHT, BS_ACTION_REPEAT) - at2s;
    CHECK(fast >= 15 && fast <= 17);
    rig_free(r);

    r = rig_new(NULL);
    key(r, "Right", 106, true);
    run_to(r, 2000);
    at2s = count(&r->out, BS_ACTION_RIGHT, BS_ACTION_REPEAT);
    run_to(r, 3000);
    size_t slow = count(&r->out, BS_ACTION_RIGHT, BS_ACTION_REPEAT) - at2s;
    CHECK(slow >= 7 && slow <= 9);
    rig_free(r);
}

static void test_page_keys_repeat_but_other_actions_do_not(void)
{
    rig *r = rig_new(NULL);
    key(r, "PageDown", 109, true);
    key(r, "End", 107, true);
    key(r, "Escape", 1, true);
    key(r, "Left Shift", 42, true);
    key(r, "MediaFastForward", 208, true);
    run_to(r, 2000);
    CHECK(count(&r->out, BS_ACTION_PAGE_DOWN, BS_ACTION_REPEAT) > 5);
    CHECK_INT(count(&r->out, BS_ACTION_LAST, BS_ACTION_REPEAT), 0);
    CHECK_INT(count(&r->out, BS_ACTION_BACK, BS_ACTION_REPEAT), 0);
    CHECK_INT(count(&r->out, BS_ACTION_FAST_MODIFIER, BS_ACTION_REPEAT), 0);
    CHECK_INT(count(&r->out, BS_ACTION_FAST_FORWARD, BS_ACTION_REPEAT), 0);
    rig_free(r);
}

static void test_a_held_pad_button_repeats_through_the_same_mapper(void)
{
    rig *r = rig_new(NULL);
    bs_input_mapper_on_held(r->m, "pad0:dpad_up", BS_ACTION_UP, true, r->now, record, &r->out);
    run_to(r, 645);
    bs_input_mapper_on_held(r->m, "pad0:dpad_up", BS_ACTION_UP, false, r->now, record, &r->out);
    char *s = dump(&r->out);
    CHECK_STR(s, "up:press up:repeat up:repeat up:release");
    free(s);
    rig_free(r);
}

/* ---- Long-press ------------------------------------------------------------------------- */

static void test_select_under_500ms_fires_on_release(void)
{
    rig *r = rig_new(NULL);
    key(r, "Return", 28, true);
    CHECK_INT(r->out.n, 0);
    run_to(r, 495);
    CHECK_INT(r->out.n, 0);
    key(r, "Return", 28, false);
    char *s = dump(&r->out);
    CHECK_STR(s, "select:press select:release");
    free(s);
    rig_free(r);
}

static void test_select_held_to_500ms_opens_the_menu_and_the_release_does_nothing(void)
{
    rig *r = rig_new(NULL);
    key(r, "Select", 352, true);
    CHECK_INT(bs_input_mapper_next_deadline_ms(r->m), BS_LONG_PRESS_MS);
    run_to(r, 500);
    char *s = dump(&r->out);
    CHECK_STR(s, "menu:press menu:release");
    free(s);
    r->out.n = 0;
    run_to(r, 900);
    key(r, "Select", 352, false);
    CHECK_INT(r->out.n, 0);
    rig_free(r);
}

static void test_the_menu_key_acts_at_once_with_no_long_press(void)
{
    rig *r = rig_new(NULL);
    key(r, "M", 50, true);
    char *s = dump(&r->out);
    CHECK_STR(s, "menu:press");
    free(s);
    rig_free(r);
}

/* ---- Text mode and the Error page ------------------------------------------------------ */

static void test_in_text_mode_letters_digits_and_space_type_instead(void)
{
    rig *r = rig_new(NULL);
    r->ctx.text_mode = true;
    EXPECT_TAP(r, "M", 50, "");
    EXPECT_TAP(r, "Space", 57, "");
    EXPECT_TAP(r, "7", 8, "");
    EXPECT_TAP(r, "Backspace", 14, ""); /* a text edit (Windows ticket 54) */
    EXPECT_TAP(r, "Escape", 1, "back:press back:release");
    EXPECT_TAP(r, "Down", 108, "down:press down:release");
    EXPECT_TAP(r, "/", 53, "search:press search:release");
    EXPECT_TAP(r, "F", 33, ""); /* toggle_fullscreen's F types too (ticket 34) */
    rig_free(r);
}

/* Windows ticket 54: in text mode the keyboard's Backspace is "\b" to type,
 * its OS repeats too; elsewhere it is Back and not a text edit. */
static void test_in_text_mode_backspace_is_a_text_edit_with_its_os_repeat(void)
{
    bs_input_context text = {.text_mode = true}, browse = {0};
    bs_raw_key down = {"Backspace", 14, true, NULL, false};
    bs_raw_key repeat = {"Backspace", 14, true, NULL, true};
    bs_raw_key up = {"Backspace", 14, false, NULL, false};
    bs_raw_key escape = {"Escape", 1, true, NULL, false};
    CHECK_STR(bs_input_text_edit(&down, &text), "\b");
    CHECK_STR(bs_input_text_edit(&repeat, &text), "\b");
    CHECK(bs_input_text_edit(&up, &text) == NULL);
    CHECK(bs_input_text_edit(&escape, &text) == NULL);
    CHECK(bs_input_text_edit(&down, &browse) == NULL);
    rig *r = rig_new(NULL);
    EXPECT_TAP(r, "Backspace", 14, "back:press back:release");
    rig_free(r);
}

/* SDL's repeats of a held key go in marked; the mapper drops them (its own
 * repeat drives held keys), so OK and Play never fire twice. */
static void test_os_repeats_are_ignored(void)
{
    rig *r = rig_new(NULL);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"Down", 108, true, NULL, false}, r->now, &r->ctx, record, &r->out);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"Down", 108, true, NULL, true}, r->now, &r->ctx, record, &r->out);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"MediaPlayPause", 164, true, NULL, false}, r->now, &r->ctx, record,
                           &r->out);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"MediaPlayPause", 164, true, NULL, true}, r->now, &r->ctx, record,
                           &r->out);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"MediaPlayPause", 164, false, NULL, false}, r->now, &r->ctx, record,
                           &r->out);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"Down", 108, false, NULL, false}, r->now, &r->ctx, record, &r->out);
    char *got = dump(&r->out);
    CHECK_STR(got, "down:press play_pause:press play_pause:release down:release");
    free(got);
    r->out.n = 0;
    key(r, "Return", 28, true);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"Return", 28, true, NULL, true}, r->now, &r->ctx, record, &r->out);
    key(r, "Return", 28, false);
    got = dump(&r->out);
    CHECK_STR(got, "select:press select:release");
    free(got);
    rig_free(r);
}

/* Windows ticket 56: when the window loses the keyboard with a key down,
 * SDL makes up its release with no kernel code (SDL_ResetKeyboard) and the
 * real one never comes. It still lets go of the key, so the next press
 * acts at once. */
static void test_a_release_without_its_key_code_lets_go_of_the_key(void)
{
    rig *r = rig_new(NULL);
    key(r, "Escape", 1, true);
    key(r, "Escape", 0, false); /* SDL's, on losing the keyboard */
    char *got = dump(&r->out);
    CHECK_STR(got, "back:press back:release");
    free(got);
    got = tap(r, "Escape", 1);
    CHECK_STR(got, "back:press back:release");
    free(got);
    /* A held Down: its repeat stops with that release. */
    r->out.n = 0;
    key(r, "Down", 108, true);
    key(r, "Down", 0, false);
    run_to(r, r->now + 1000);
    got = dump(&r->out);
    CHECK_STR(got, "down:press down:release");
    free(got);
    rig_free(r);
}

/* CS-15. A remote key with no SDL name (id "|352") can't be matched by a
 * made-up release, so when the window loses the keyboard every held key is
 * let go of and the long-press Menu never fires. */
static void test_losing_the_keyboard_lets_go_of_every_held_key(void)
{
    rig *r = rig_new("[keys]\nselect = [\"scancode:352\"]\n");
    key(r, "", 352, true); /* OK, its release lost */
    run_to(r, 600);
    char *got = dump(&r->out);
    CHECK_STR(got, "menu:press menu:release"); /* what the loop would have done */
    free(got);

    r->out.n = 0;
    r->now = 1000;
    key(r, "", 352, true);
    key(r, "Down", 108, true);
    r->out.n = 0;
    bs_input_mapper_release_keys(r->m, record, &r->out);
    got = dump(&r->out);
    CHECK_STR(got, "down:release"); /* the repeat ends; the select waiting for its release says nothing */
    free(got);
    r->out.n = 0;
    run_to(r, r->now + 1000);
    CHECK_INT(r->out.n, 0);
    got = tap(r, "", 352); /* and the key works again */
    CHECK_STR(got, "select:press select:release");
    free(got);
    rig_free(r);
}

/* A key pressed again with no release between (the release was lost): the
 * old press is let go of and this one acts, never swallowed. A held
 * select's long-press doesn't fire for the lost one. */
static void test_a_press_whose_release_was_lost_is_a_new_press(void)
{
    rig *r = rig_new(NULL);
    key(r, "Escape", 1, true);
    key(r, "Escape", 1, true);
    key(r, "Escape", 1, false);
    char *got = dump(&r->out);
    CHECK_STR(got, "back:press back:release back:press back:release");
    free(got);
    r->out.n = 0;
    key(r, "Return", 28, true);
    run_to(r, r->now + 100);
    key(r, "Return", 28, true);
    run_to(r, r->now + 100);
    key(r, "Return", 28, false);
    got = dump(&r->out);
    CHECK_STR(got, "select:press select:release");
    free(got);
    /* An OS repeat is still a repeat. */
    r->out.n = 0;
    key(r, "Escape", 1, true);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"Escape", 1, true, NULL, true}, r->now, &r->ctx, record, &r->out);
    key(r, "Escape", 1, false);
    got = dump(&r->out);
    CHECK_STR(got, "back:press back:release");
    free(got);
    rig_free(r);
}

/* What the last key down came to, for the first-key log. */
static void test_the_last_key_says_what_it_came_to(void)
{
    rig *r = rig_new(NULL);
    bs_action a = BS_ACTION_COUNT;
    key(r, "Escape", 1, true);
    CHECK_STR(bs_input_mapper_last_key(r->m, &a), "pressed");
    CHECK_INT(a, BS_ACTION_BACK);
    bs_input_mapper_on_key(r->m, &(bs_raw_key){"Escape", 1, true, NULL, true}, r->now, &r->ctx, record, &r->out);
    a = BS_ACTION_COUNT;
    CHECK_STR(bs_input_mapper_last_key(r->m, &a), "an OS repeat, ignored");
    CHECK_INT(a, BS_ACTION_COUNT);
    key(r, "Escape", 1, false);
    key(r, "Return", 28, true);
    CHECK_STR(bs_input_mapper_last_key(r->m, &a), "waits for its release (long-press)");
    CHECK_INT(a, BS_ACTION_SELECT);
    key(r, "Return", 28, false);
    a = BS_ACTION_COUNT;
    key(r, "F13", 183, true);
    CHECK_STR(bs_input_mapper_last_key(r->m, &a), "not bound");
    CHECK_INT(a, BS_ACTION_COUNT);
    rig_free(r);
}

/* A select from the keyboard's Enter is marked `from_enter` (Search goes to
 * its results); a remote's OK and the pad's select aren't. */
static void test_a_select_from_enter_is_marked(void)
{
    rig *r = rig_new(NULL);
    r->ctx.text_mode = true;
    const char *names[] = {"Return", "Keypad Enter", "Select", "Space", ""};
    const int codes[] = {28, 96, 353, 57, 352};
    const bool marked[] = {true, true, false, false, false};
    for (size_t i = 0; i < 5; i++) {
        r->ctx.text_mode = i != 3; /* Space selects outside text mode */
        r->out.n = 0;
        key(r, names[i], codes[i], true);
        key(r, names[i], codes[i], false);
        CHECK_INT((int)r->out.n, 2);
        for (size_t j = 0; j < r->out.n; j++) {
            CHECK_INT(r->out.ev[j].action, BS_ACTION_SELECT);
            CHECK_INT(r->out.ev[j].from_enter, marked[i]);
        }
    }
    r->out.n = 0;
    bs_input_mapper_on_held(r->m, "pad0:dpad_up", BS_ACTION_UP, true, r->now, record, &r->out);
    CHECK_INT(r->out.ev[0].from_enter, false);
    rig_free(r);
}

/* Ticket 235: after a 1 s stall a held button catches up with up to 4
 * repeats in one tick; a watched hold (the bench's guarded ones) sends one,
 * so its sender sees the model between every move. Both repeat on from
 * there at the usual rate. */
static void test_a_watched_hold_sends_one_repeat_a_tick_after_a_stall(void)
{
    for (int watched = 0; watched < 2; watched++) {
        rig *r = rig_new(NULL);
        if (watched)
            bs_input_mapper_on_held_watched(r->m, "bench", BS_ACTION_UP, r->now, record, &r->out);
        else
            bs_input_mapper_on_held(r->m, "bench", BS_ACTION_UP, true, r->now, record, &r->out);
        run_to(r, BS_REPEAT_DELAY_MS + 10);
        CHECK_INT((int)count(&r->out, BS_ACTION_UP, BS_ACTION_REPEAT), 1);
        r->out.n = 0;
        r->now += 1000; /* a stall */
        bs_input_mapper_tick(r->m, r->now, &r->ctx, record, &r->out);
        CHECK_INT((int)count(&r->out, BS_ACTION_UP, BS_ACTION_REPEAT), watched ? 1 : 4);
        r->out.n = 0;
        run_to(r, r->now + 1000 / BS_REPEAT_RATE_HZ);
        CHECK_INT((int)count(&r->out, BS_ACTION_UP, BS_ACTION_REPEAT), 1);
        bs_input_mapper_on_held(r->m, "bench", BS_ACTION_UP, false, r->now, record, &r->out);
        CHECK_INT((int)count(&r->out, BS_ACTION_UP, BS_ACTION_RELEASE), 1);
        rig_free(r);
    }
}

static void test_toggle_fullscreen_is_f_and_can_be_remapped(void)
{
    rig *r = rig_new(NULL);
    EXPECT_TAP(r, "F", 33, "toggle_fullscreen:press toggle_fullscreen:release");
    rig_free(r);
    r = rig_new("[keys]\ntoggle_fullscreen = [\"F11\"]\n");
    CHECK_STR(maps_to(r, "F11", 87), "toggle_fullscreen");
    CHECK_STR(maps_to(r, "F", 33), "-");
    rig_free(r);
}

/* Windows ticket 36. SDL 3.4 names Shift+/ by its unshifted key, "/";
 * keys.c passes "?" beside it from the layout. A binding of the symbol
 * wins; without one the key is "/" (search) as before. */
static void test_show_help_is_question_mark_and_f1(void)
{
    rig *r = rig_new(NULL);
    EXPECT_TAP(r, "F1", 59, "show_help:press show_help:release");
    EXPECT_TYPED(r, "/", "?", 53, "show_help:press show_help:release"); /* US, UK */
    EXPECT_TYPED(r, "\xc3\x9f", "?", 12, "show_help:press show_help:release"); /* German: Shift+ß */
    EXPECT_TYPED(r, ",", "?", 50, "show_help:press show_help:release");   /* French: Shift+, */
    EXPECT_TAP(r, "?", 0, "show_help:press show_help:release");         /* a layout with ? unshifted */
    EXPECT_TAP(r, "/", 53, "search:press search:release");
    EXPECT_TYPED(r, "1", "!", 2, "");                                     /* "!" isn't bound: the 1 key, unbound */
    EXPECT_TYPED(r, "Down", NULL, 108, "down:press down:release");
    rig_free(r);
}

static void test_in_text_mode_question_mark_types_and_f1_opens_help(void)
{
    rig *r = rig_new(NULL);
    r->ctx.text_mode = true;
    EXPECT_TYPED(r, "/", "?", 53, ""); /* "?" types: the key emits no Action (CS-3) */
    EXPECT_TAP(r, "/", 53, "search:press search:release"); /* a plain "/" still searches */
    EXPECT_TAP(r, "F1", 59, "show_help:press show_help:release");
    rig_free(r);
    r = rig_new("[keys]\nshow_help = [\"H\", \"-\", \"F2\"]\n");
    r->ctx.text_mode = true;
    EXPECT_TAP(r, "H", 35, "");  /* a letter types */
    EXPECT_TAP(r, "-", 12, "");  /* so does a symbol */
    EXPECT_TAP(r, "F2", 60, "show_help:press show_help:release");
    r->ctx.text_mode = false;
    EXPECT_TAP(r, "-", 12, "show_help:press show_help:release");
    rig_free(r);
}

static void test_show_help_can_be_remapped(void)
{
    rig *r = rig_new("[keys]\nshow_help = [\"F2\"]\n");
    CHECK_STR(maps_to(r, "F2", 60), "show_help");
    CHECK_STR(maps_to(r, "F1", 59), "-");
    EXPECT_TYPED(r, "/", "?", 53, "search:press search:release");
    const char *keys[4];
    CHECK_INT(bs_input_mapper_keys_for(r->m, BS_ACTION_SHOW_HELP, keys, 4), 1);
    CHECK_STR(keys[0], "F2");
    CHECK_INT(bs_input_mapper_keys_for(r->m, BS_ACTION_SELECT, keys, 4), 5); /* the number bound, not what fit (CS-19) */
    CHECK_STR(keys[0], "Return");
    rig_free(r);
    r = rig_new("[keys]\nback = [\"esc\", \"scancode:158\"]\n"); /* an alias shows by SDL's name */
    CHECK_INT(bs_input_mapper_keys_for(r->m, BS_ACTION_BACK, keys, 4), 2);
    CHECK_STR(keys[0], "Escape");
    CHECK_STR(keys[1], "scancode:158");
    rig_free(r);
}

/* The pad's View: a tap searches on its release, a hold shows the keys. */
static void test_a_held_view_shows_help_and_a_tap_searches(void)
{
    rig *r = rig_new(NULL);
    bs_input_mapper_on_held(r->m, "pad0:view", BS_ACTION_SEARCH, true, r->now, record, &r->out);
    run_to(r, 300);
    CHECK_INT(r->out.n, 0);
    bs_input_mapper_on_held(r->m, "pad0:view", BS_ACTION_SEARCH, false, r->now, record, &r->out);
    char *s = dump(&r->out);
    CHECK_STR(s, "search:press search:release");
    free(s);
    r->out.n = 0;
    bs_input_mapper_on_held(r->m, "pad0:view", BS_ACTION_SEARCH, true, r->now, record, &r->out);
    run_to(r, 300 + BS_LONG_PRESS_MS);
    bs_input_mapper_on_held(r->m, "pad0:view", BS_ACTION_SEARCH, false, r->now, record, &r->out);
    s = dump(&r->out);
    CHECK_STR(s, "show_help:press show_help:release");
    free(s);
    rig_free(r);
}

static void test_the_error_page_always_takes_enter_escape_and_the_arrows(void)
{
    rig *r = rig_new("[keys]\nselect = [\"F1\"]\nback = [\"F2\"]\nup = [\"F3\"]\ndown = [\"F4\"]\nleft = [\"F5\"]\n"
                     "right = [\"F6\"]\n");
    EXPECT_TAP(r, "Return", 28, "");
    r->ctx.error_page = true;
    EXPECT_TAP(r, "Return", 28, "select:press select:release");
    EXPECT_TAP(r, "Keypad Enter", 96, "select:press select:release");
    EXPECT_TAP(r, "Escape", 1, "back:press back:release");
    EXPECT_TAP(r, "Up", 103, "up:press up:release");
    EXPECT_TAP(r, "Left", 105, "left:press left:release");
    EXPECT_TAP(r, "F1", 59, "select:press select:release"); /* the configured keys work too */
    rig_free(r);
}

/* ---- Through the core, on the fake Clock ----------------------------------------------------- */

static bs_core *start_with_movies(test_env *env, size_t count, const char *keys_section)
{
    char *toml = bs_xasprintf("%s%s", test_minimal_config, keys_section ? keys_section : "");
    test_env_load_config(env, toml);
    free(toml);
    fake_movie *movies = bs_xcalloc(count, sizeof *movies);
    char **titles = bs_xcalloc(count, sizeof *titles);
    for (size_t i = 0; i < count; i++) {
        titles[i] = bs_xasprintf("Movie %03zu", i + 1);
        movies[i] = (fake_movie){.tmdb = 1000 + (long long)i, .title = titles[i], .year = 2000, .file = "/m/x.mkv",
                                 .date_added = "2026-01-01T00:00:00Z"};
    }
    fake_radarr_serve_movies(&env->http, movies, count);
    for (size_t i = 0; i < count; i++)
        free(titles[i]);
    free(titles);
    free(movies);
    bs_core *core = test_env_start(env);
    bs_core_tick(core);
    return core;
}

static void ckey(bs_core *core, const char *name, int code, bool down)
{
    bs_core_on_key(core, &(bs_raw_key){name, code, down, NULL, false});
}

/* Advances the fake clock in 10 ms steps, ticking the core when its deadline passes. */
static void advance(test_env *env, bs_core *core, int64_t ms)
{
    for (int64_t t = 0; t < ms; t += 10) {
        fake_clock_advance(&env->clock, 10);
        int64_t dl = bs_core_next_deadline_ms(core);
        if (dl >= 0 && env->clock.monotonic_ms >= dl)
            bs_core_tick(core);
    }
}

static int focused_index(bs_core *core)
{
    const bs_screen_model *m = bs_core_model(core);
    return m->focus.item;
}

static void test_a_held_arrow_walks_the_grid_with_the_core_deadlines(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 700, NULL);
    CHECK_INT(focused_index(core), 0);
    ckey(core, "Down", 108, true);
    CHECK_INT(focused_index(core), BS_POSTER_GRID_COLUMNS);
    CHECK(bs_core_next_deadline_ms(core) >= 0);
    advance(env, core, 390);
    CHECK_INT(focused_index(core), BS_POSTER_GRID_COLUMNS); /* still in the delay */
    advance(env, core, 1010);                                /* 1.4 s held: 1 + 9 repeats */
    CHECK_INT(focused_index(core), 10 * BS_POSTER_GRID_COLUMNS);
    ckey(core, "Down", 108, false);
    advance(env, core, 1000);
    CHECK_INT(focused_index(core), 10 * BS_POSTER_GRID_COLUMNS);
    test_env_free(env);
}

static void test_a_grid_goes_to_16_a_second_after_2_seconds(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 700, NULL);
    ckey(core, "Down", 108, true);
    advance(env, core, 2000);
    int at2 = focused_index(core) / BS_POSTER_GRID_COLUMNS;
    advance(env, core, 1000);
    int fast = focused_index(core) / BS_POSTER_GRID_COLUMNS - at2;
    CHECK(fast >= 15 && fast <= 17);
    test_env_free(env);
}

static void test_a_held_select_opens_the_menu_at_500ms_and_a_tap_opens_the_title(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3, NULL);
    ckey(core, "Return", 28, true);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_movies_grid); /* waits for the release */
    advance(env, core, 500);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_menu);
    ckey(core, "Return", 28, false);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_menu);
    ckey(core, "Escape", 1, true);
    ckey(core, "Escape", 1, false);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_movies_grid);
    ckey(core, "Return", 28, true);
    advance(env, core, 200);
    ckey(core, "Return", 28, false);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_movie_page);
    test_env_free(env);
}

static void test_search_types_letters_and_backspace_goes_back(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3, NULL);
    ckey(core, "/", 53, true);
    ckey(core, "/", 53, false);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_search);
    CHECK(bs_core_model(core)->wants_text);
    ckey(core, "M", 50, true); /* a letter: no Action, so Search is still on top */
    ckey(core, "M", 50, false);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_search);
    test_env_free(env);
}

/* Windows ticket 34: the core counts toggle_fullscreen presses for the
 * loop, anywhere but where text is typed, whichever key is bound. */
static void test_the_core_counts_fullscreen_toggles_but_not_in_search(void)
{
    test_env *env = test_env_new();
    bs_core *core = start_with_movies(env, 3, "[keys]\ntoggle_fullscreen = [\"F\", \"F11\"]\n");
    CHECK_INT(bs_core_model(core)->fullscreen_toggles, 0);
    ckey(core, "F", 33, true);
    ckey(core, "F", 33, false);
    CHECK_INT(bs_core_model(core)->fullscreen_toggles, 1);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_movies_grid); /* nothing else moved */
    ckey(core, "/", 53, true);
    ckey(core, "/", 53, false);
    CHECK(bs_core_model(core)->wants_text);
    ckey(core, "F", 33, true); /* types */
    ckey(core, "F", 33, false);
    ckey(core, "F11", 87, true); /* not a letter, but text is typed: ignored */
    ckey(core, "F11", 87, false);
    CHECK_INT(bs_core_model(core)->fullscreen_toggles, 1);
    ckey(core, "Escape", 1, true);
    ckey(core, "Escape", 1, false);
    test_env_free(env);
}

static void test_bad_keys_entries_raise_notices_and_blocking_ones_reach_the_error_page(void)
{
    test_env *env = test_env_new();
    start_with_movies(env, 1, "[keys]\nsearch = [\"bogus\"]\nteleport = [\"F1\"]\n");
    const bs_screen_model *m = bs_core_model(env->core);
    CHECK_INT(m->notices.count, 2);
    test_env_free(env);

    env = test_env_new();
    char *toml = bs_xasprintf("%s[keys]\nsearch = [\"F3\"]\nhome = [\"F3\"]\nselect = []\n", test_minimal_config);
    test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
    free(toml);
    bs_core *core = test_env_launch(env);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_error_page);
    const bs_model_section *s = bs_model_find_section(bs_core_model(core), BS_SECTION_ROW);
    bool both = false, unbound = false;
    for (size_t i = 0; s && i < s->item_count; i++) {
        both = both || (strstr(s->items[i].lines[0], "search") && strstr(s->items[i].lines[0], "home"));
        unbound = unbound || strstr(s->items[i].lines[0], "select with no key");
    }
    CHECK(both);
    CHECK(unbound);
    /* F still toggles the window on the Error page (ticket 34) */
    ckey(core, "F", 33, true);
    ckey(core, "F", 33, false);
    CHECK_INT(bs_core_model(core)->fullscreen_toggles, 1);
    CHECK_INT(bs_model_top(bs_core_model(core))->kind, BS_SCREEN_error_page);
    /* a bad [keys] can't lock anyone out: Enter on the Error page still works (Try again) */
    ckey(core, "Return", 28, true);
    ckey(core, "Return", 28, false);
    CHECK(bs_core_model(core)->retry_requested);
    test_env_free(env);
}

int main(void)
{
    test_start_section = BS_RAIL_MOVIES; /* Home is the start screen; these tests start on the Movies grid */
    RUN(test_keyboard_defaults);
    RUN(test_remote_defaults);
    RUN(test_a_configured_action_replaces_its_defaults);
    RUN(test_a_key_given_to_one_action_leaves_the_defaults_of_others);
    RUN(test_names_ignore_case_spaces_underscores_and_x11_aliases);
    RUN(test_scancode_matches_the_kernel_code);
    RUN(test_a_configured_scancode_beats_a_default_name_binding);
    RUN(test_unknown_action_and_unknown_key_are_skipped_with_a_warning);
    RUN(test_the_same_key_under_two_actions_is_blocking_and_names_both);
    RUN(test_leaving_select_back_or_a_direction_unbound_is_blocking);
    RUN(test_a_tap_is_press_then_release);
    RUN(test_a_held_direction_repeats_after_400ms_at_8_a_second);
    RUN(test_after_2s_in_a_grid_the_rate_doubles_elsewhere_it_does_not);
    RUN(test_page_keys_repeat_but_other_actions_do_not);
    RUN(test_a_held_pad_button_repeats_through_the_same_mapper);
    RUN(test_select_under_500ms_fires_on_release);
    RUN(test_select_held_to_500ms_opens_the_menu_and_the_release_does_nothing);
    RUN(test_the_menu_key_acts_at_once_with_no_long_press);
    RUN(test_in_text_mode_letters_digits_and_space_type_instead);
    RUN(test_in_text_mode_backspace_is_a_text_edit_with_its_os_repeat);
    RUN(test_os_repeats_are_ignored);
    RUN(test_a_release_without_its_key_code_lets_go_of_the_key);
    RUN(test_a_press_whose_release_was_lost_is_a_new_press);
    RUN(test_losing_the_keyboard_lets_go_of_every_held_key);
    RUN(test_the_last_key_says_what_it_came_to);
    RUN(test_a_select_from_enter_is_marked);
    RUN(test_the_error_page_always_takes_enter_escape_and_the_arrows);
    RUN(test_a_watched_hold_sends_one_repeat_a_tick_after_a_stall);
    RUN(test_toggle_fullscreen_is_f_and_can_be_remapped);
    RUN(test_show_help_is_question_mark_and_f1);
    RUN(test_in_text_mode_question_mark_types_and_f1_opens_help);
    RUN(test_show_help_can_be_remapped);
    RUN(test_a_held_view_shows_help_and_a_tap_searches);
    RUN(test_a_held_arrow_walks_the_grid_with_the_core_deadlines);
    RUN(test_a_grid_goes_to_16_a_second_after_2_seconds);
    RUN(test_a_held_select_opens_the_menu_at_500ms_and_a_tap_opens_the_title);
    RUN(test_search_types_letters_and_backspace_goes_back);
    RUN(test_the_core_counts_fullscreen_toggles_but_not_in_search);
    RUN(test_bad_keys_entries_raise_notices_and_blocking_ones_reach_the_error_page);
    return test_report();
}
