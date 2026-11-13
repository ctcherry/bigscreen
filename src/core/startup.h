/*
 * Startup checks. The blocking tier: the config parses
 * and has its required keys, every [[path_map]] `to` exists, and the
 * cache, data and state (log) dirs are writable. Any failure means the
 * Error page instead of Home; `bigscreen --check` prints the same report.
 *
 * The non-blocking tier contacts both Catalog Sources: the source check's
 * steps (check_steps.h), run blocking by bs_startup_run_sources for
 * `bigscreen --check`, which appends to the same report and runs both
 * tiers. The app runs the same steps after Home and raises Notices
 * (background_checks.h).
 */
#ifndef BS_STARTUP_H
#define BS_STARTUP_H

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"
#include "core/paths.h"
#include "core/ports.h"

typedef enum bs_check_status {
    BS_CHECK_PASS,
    BS_CHECK_WARN,
    BS_CHECK_FAIL,
} bs_check_status;

typedef struct bs_check {
    bs_check_status status;
    char *key;     /* config key, "path_map[2].to", "dirs.cache", or "" */
    char *message; /* one sentence; for failures it names the fix */
} bs_check;

typedef struct bs_check_report {
    bs_check *items;
    size_t count;
    size_t cap;
} bs_check_report;

void bs_check_report_add(bs_check_report *report, bs_check_status status, const char *key, const char *fmt, ...)
    BS_PRINTF(4, 5);
size_t bs_check_report_count(const bs_check_report *report, bs_check_status status);
void bs_check_report_clear(bs_check_report *report);

typedef struct bs_startup {
    bool needs_setup;               /* no config file: the template was written */
    bs_config_result *config_result; /* NULL when needs_setup */
    bs_check_report report;
    size_t shares_at;               /* where bs_startup_add_shares puts the [[path_map]] lines */
} bs_startup;

/* Runs the blocking tier. When the config file doesn't exist, writes the
 * commented template there and reports only the "needs setting up"
 * sentence. Never returns NULL. */
bs_startup *bs_startup_run_blocking(const bs_fs_port *fs, const bs_paths *paths, const char *config_path);
/* The blocking tier in steps, which together make the same report as
 * bs_startup_run_blocking. A plain launch checks the config on the main
 * thread and the rest beside the window (cli.c, ticket 27):
 *   - run_config: the config file (or its template) and [keys], whose key
 *     names SDL answers, so on the main thread before SDL starts. Never
 *     returns NULL.
 *   - check_shares: every [[path_map]] `to` on the Media Share, a round
 *     trip each (seconds when the share has idled or the NAS sleeps), into
 *     `out`. Reads only the config, so it can run on its own thread while
 *     the startup is used elsewhere. add_shares then puts those lines in
 *     the report where run_blocking has them (and empties `shares`).
 *   - check_dirs: the cache, data and state dirs (a file written and
 *     deleted in each).
 * The last three do nothing (but empty `shares`) when needs_setup. */
bs_startup *bs_startup_run_config(const bs_fs_port *fs, const bs_paths *paths, const char *config_path);
void bs_startup_check_shares(const bs_startup *startup, const bs_fs_port *fs, bs_check_report *out);
void bs_startup_add_shares(bs_startup *startup, bs_check_report *shares);
void bs_startup_check_dirs(bs_startup *startup, const bs_fs_port *fs, const bs_paths *paths);
bool bs_startup_ok(const bs_startup *startup);

/* The non-blocking tier, for each Catalog Source (the steps of
 * check_steps.h, with blocking GETs and probes): it answers
 * /system/status with its key (and is the right app); every root folder
 * has a [[path_map]] rule; and one sample file per root folder exists and
 * is readable after rewriting. Needs a valid config; does nothing without
 * one. Failures are BS_CHECK_FAIL items with one sentence each; the lines
 * for a source come first, then one per root folder in its order. */
void bs_startup_run_sources(bs_startup *startup, const bs_fs_port *fs, const bs_http_port *http);
void bs_startup_free(bs_startup *startup);

#endif
