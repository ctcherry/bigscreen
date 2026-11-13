/*
 * The core test seam: a temp directory tree, the six fakes, and the real
 * headless core over real catalog.db/state.db on those temp dirs.
 *
 *     test_env *env = test_env_new();
 *     test_env_write_config(env, "[sonarr]\nurl = ...");
 *     bs_core *core = test_env_start(env);   // needs a valid config
 *     ...drive it with Actions / fake events, check the Screen Model...
 *     test_env_free(env);
 */
#ifndef BS_TEST_HARNESS_H
#define BS_TEST_HARNESS_H

#include "core/config.h"
#include "core/core.h"
#include "fakes.h"

typedef struct test_env {
    char *root;
    char *config_path; /* root/config/bigscreen/config.toml */
    char *share_dir;   /* root/share: a stand-in Media Share */
    bs_dirs dirs;      /* root/cache, root/data, root/state */

    fake_clock clock;
    fake_fs fs;
    fake_http http;
    fake_player player;
    fake_display display;
    fake_artwork artwork;
    bs_ports ports;

    bs_config_result *config_result;
    bs_core *core;
    /* Run the non-blocking startup checks (background_checks.h) from the
     * first tick. Off by default: most tests don't want their HTTP. */
    bool run_background_checks;
    bs_startup *startup; /* from test_env_launch */
} test_env;

test_env *test_env_new(void);
/* Stops the core and removes the temp tree. */
void test_env_free(test_env *env);

/* Writes root/<relpath> (creating parent dirs) and returns the absolute
 * path, owned by the env. */
const char *test_env_write(test_env *env, const char *relpath, const char *contents, unsigned mode);
/* Makes root/<relpath> as a directory and returns its absolute path. */
const char *test_env_mkdir(test_env *env, const char *relpath);

/* Writes config.toml (mode 0600) and loads it through the fake fs. The
 * result is owned by the env. */
const bs_config_result *test_env_load_config(test_env *env, const char *toml);

/* A config with every required key set, for tests that don't care. */
extern const char test_minimal_config[];

/* Loads test_minimal_config (unless a config was loaded already) and
 * starts the core. Fails the test run if the config has errors. */
bs_core *test_env_start(test_env *env);

/* Home is the start screen (ticket 15). From the section root, through the
 * rail as the Household would: focus the rail, move to `section`, Select. */
void test_open_section(bs_core *core, bs_rail_section section);
/* Set once in a test file's main() for files whose tests are about another
 * section (the Movies grid, the Movie page, playback): test_env_start and
 * test_env_launch then open it right after the core starts (as
 * test_open_section). -1 (the default) stays on Home. */
extern int test_start_section;
void test_env_stop(test_env *env);

/* Ticks the core while its next deadline is due on the fake clock (at or
 * before the clock's monotonic time), at most 1,000 times: the Search
 * Index's slices after a Titles change, a check waiting to start. The
 * clock does not move. */
void test_settle(test_env *env);

/* Ticket 68: Back or stop during playback asks "Stop watching?" (Keep
 * watching focused). This answers Stop, as the Household would: Right,
 * then OK. False (and nothing pressed) when the dialog isn't up. Test
 * files use ANSWER_STOP(core), which CHECKs that it was. */
bool test_answer_stop(bs_core *core);
#define ANSWER_STOP(core) CHECK(test_answer_stop(core))

/* What the CLI does at launch and again for Try again: run the blocking
 * startup checks over config.toml as it is now (writing the template when
 * there is none), then open the core for the result, which is the Error
 * page when they failed. The previous startup and core are replaced. */
bs_core *test_env_launch(test_env *env);

#endif
