/*
 * A plain launch's surroundings on Windows (app_os.h): a stub for now. The
 * CLI commands are complete; the window and libmpv come with ticket 15,
 * single instance with ticket 12, and the Display and `display-modes` with
 * ticket 14. Until then a launch runs the startup checks and opens the core
 * as on Linux, then says the window isn't in this build yet and exits 1
 * (the same "couldn't open its window" ending as Linux with no display).
 */
#include "cli/app_os.h"

#include <stdio.h>
#include <stdlib.h>

#include "cli/cli.h"
#include "core/log.h"
#include "core/util.h"

struct bs_app_os {
    int unused;
};

bs_app_os *bs_app_os_start(const bs_paths *paths)
{
    (void)paths;
    return bs_xcalloc(1, sizeof(bs_app_os));
}

void bs_app_os_add_ports(bs_app_os *os, const char *font_dir, bs_ports *ports)
{
    (void)os;
    (void)font_dir;
    ports->player = NULL;
    ports->display = NULL;
}

int bs_app_os_run_window(bs_app_os *os, bs_core *core, const bs_app_window *window)
{
    (void)os;
    (void)core;
    (void)window;
    const char *msg = "bigscreen couldn't open its window: the window isn't available in this Windows build yet. "
                      "The commands (--check, --check --files, paths, keys) work.";
    BS_LOG_E("app", "%s", msg);
    printf("%s\n", msg);
    return BS_EXIT_FAILED;
}

void bs_app_os_closing(bs_app_os *os) { (void)os; }

void bs_app_os_free(bs_app_os *os) { free(os); }

int bs_app_os_display_modes(const bs_paths *paths)
{
    (void)paths;
    printf("bigscreen display-modes isn't available in this Windows build yet.\n");
    return BS_EXIT_FAILED;
}
