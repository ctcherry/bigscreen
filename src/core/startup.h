/*
 * Startup checks. The blocking tier is local and fast: the config parses
 * and has its required keys, every [[path_map]] `to` exists, and the
 * cache, data and state (log) dirs are writable. Any failure means the
 * Error page instead of Home; `bigscreen --check` prints the same report.
 *
 * The non-blocking tier (bs_startup_run_sources) contacts both Catalog
 * Sources and appends to the same report. In the app it runs after Home
 * and raises Notices; `bigscreen --check` runs both tiers.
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
} bs_startup;

/* Runs the blocking tier. When the config file doesn't exist, writes the
 * commented template there and reports only the "needs setting up"
 * sentence. Never returns NULL. */
bs_startup *bs_startup_run_blocking(const bs_fs_port *fs, const bs_paths *paths, const char *config_path);
bool bs_startup_ok(const bs_startup *startup);

/* The non-blocking tier, for each Catalog Source: it answers
 * /system/status with its key (and is the right app); every root folder
 * has a [[path_map]] rule; and one sample file per root folder exists and
 * is readable after rewriting. Needs a valid config; does nothing without
 * one. Failures are BS_CHECK_FAIL items with one sentence each. */
void bs_startup_run_sources(bs_startup *startup, const bs_fs_port *fs, const bs_http_port *http);
void bs_startup_free(bs_startup *startup);

#endif
