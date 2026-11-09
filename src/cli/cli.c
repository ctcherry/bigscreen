#include "cli/cli.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/core.h"
#include "core/log.h"
#include "core/paths.h"
#include "core/startup.h"
#include "core/util.h"
#include "platform/platform.h"

typedef struct cli_options {
    const char *config_path; /* NULL: the XDG default */
    bool check;
    bool help;
} cli_options;

static const char usage_text[] =
    "Usage: bigscreen [--config <path>]\n"
    "       bigscreen --check [--config <path>]\n"
    "\n"
    "  --config <path>  use this config file instead of\n"
    "                   $XDG_CONFIG_HOME/bigscreen/config.toml\n"
    "  --check          run the startup checks and exit non-zero on failure\n"
    "  --help           show this help\n";

static bool parse_args(int argc, char **argv, cli_options *opt)
{
    *opt = (cli_options){0};
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--check") == 0) {
            opt->check = true;
        } else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            opt->help = true;
        } else if (strcmp(a, "--config") == 0) {
            if (i + 1 >= argc || !argv[i + 1][0]) {
                fprintf(stderr, "bigscreen: --config needs a path.\n");
                return false;
            }
            opt->config_path = argv[++i];
        } else if (strncmp(a, "--config=", 9) == 0 && a[9]) {
            opt->config_path = a + 9;
        } else {
            fprintf(stderr, "bigscreen: unknown option \"%s\".\n", a);
            return false;
        }
    }
    return true;
}

static const char *env_lookup(const char *name) { return getenv(name); }

/* Opens the log file (best effort; --check reports an unwritable dir). */
static void open_log(bs_log_file_sink *sink, const bs_paths *paths, const bs_startup *startup)
{
    const bs_config_result *cr = startup->config_result;
    if (cr && cr->config)
        bs_log_set_level(cr->config->log_level);
    const bs_fs_port *fs = bs_posix_fs();
    if (fs->make_dirs(fs->self, paths->dirs.state, 0700) == 0)
        bs_log_file_sink_open(sink, paths->log_file);
}

static const char *status_mark(bs_check_status status)
{
    switch (status) {
    case BS_CHECK_PASS: return "✓"; /* ✓ */
    case BS_CHECK_WARN: return "!";
    case BS_CHECK_FAIL: return "✗"; /* ✗ */
    }
    return "?";
}

static int run_check(const bs_startup *startup)
{
    const bs_check_report *r = &startup->report;
    for (size_t i = 0; i < r->count; i++)
        printf("%s %s\n", status_mark(r->items[i].status), r->items[i].message);
    size_t fails = bs_check_report_count(r, BS_CHECK_FAIL);
    size_t warns = bs_check_report_count(r, BS_CHECK_WARN);
    if (fails) {
        printf("\nStartup checks failed: %zu %s", fails, fails == 1 ? "problem" : "problems");
        if (warns)
            printf(" and %zu %s", warns, warns == 1 ? "warning" : "warnings");
        printf(".\n");
    } else if (warns) {
        printf("\nStartup checks passed with %zu %s.\n", warns, warns == 1 ? "warning" : "warnings");
    } else {
        printf("\nStartup checks passed.\n");
    }
    BS_LOG_I("check", "startup checks: %zu failed, %zu warned", fails, warns);
    return fails ? BS_EXIT_FAILED : BS_EXIT_OK;
}

static int run_app(const bs_paths *paths, const bs_startup *startup)
{
    const bs_check_report *r = &startup->report;
    for (size_t i = 0; i < r->count; i++) {
        if (r->items[i].status == BS_CHECK_FAIL)
            BS_LOG_E("startup", "%s", r->items[i].message);
        else if (r->items[i].status == BS_CHECK_WARN)
            BS_LOG_W("startup", "%s", r->items[i].message);
    }
    if (!bs_startup_ok(startup)) {
        /* Until the Error page exists (ticket 20), the sentences go to the
         * terminal and the log; the UI will show them full screen. */
        for (size_t i = 0; i < r->count; i++)
            if (r->items[i].status == BS_CHECK_FAIL)
                printf("%s\n", r->items[i].message);
        return BS_EXIT_FAILED;
    }

    bs_ports ports = {
        .clock = bs_posix_clock(),
        .fs = bs_posix_fs(),
        /* http, player and display adapters arrive with their tickets. */
    };
    bs_diags diags = {0};
    bs_core *core = bs_core_open(
        &(bs_core_init){.config = startup->config_result->config, .ports = &ports, .dirs = &paths->dirs}, &diags);
    for (size_t i = 0; i < diags.count; i++)
        BS_LOG_E("startup", "%s", diags.items[i].message);
    bs_diags_clear(&diags);
    if (!core)
        return BS_EXIT_FAILED;
    BS_LOG_I("app", "core ready; there is no UI yet, so exiting");
    bs_core_close(core);
    return BS_EXIT_OK;
}

int bs_cli_main(int argc, char **argv)
{
    cli_options opt;
    if (!parse_args(argc, argv, &opt)) {
        fputs(usage_text, stderr);
        return BS_EXIT_USAGE;
    }
    if (opt.help) {
        fputs(usage_text, stdout);
        return BS_EXIT_OK;
    }

    bs_log_file_sink sink = {0};
    bs_log_file_sink_install(&sink);

    bs_paths paths;
    if (!bs_paths_from_env(env_lookup, &paths)) {
        BS_LOG_E("startup", "HOME isn't set and neither are the XDG_*_HOME variables, so bigscreen doesn't know where its files go. Set HOME.");
        return BS_EXIT_FAILED;
    }
    const char *config_path = opt.config_path ? opt.config_path : paths.config_file;

    bs_startup *startup = bs_startup_run_blocking(bs_posix_fs(), &paths, config_path);
    open_log(&sink, &paths, startup);
    BS_LOG_I("startup", "bigscreen %s, config %s", BS_VERSION, config_path);

    int rc = opt.check ? run_check(startup) : run_app(&paths, startup);

    bs_startup_free(startup);
    bs_paths_free(&paths);
    bs_log_file_sink_close(&sink);
    bs_log_set_sink(NULL, NULL);
    return rc;
}
