#include "cli/cli.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cli/supervisor.h"
#include "core/core.h"
#include "core/file_check.h"
#include "core/log.h"
#include "core/path_suggest.h"
#include "core/paths.h"
#include "core/startup.h"
#include "core/tunables.h"
#include "core/util.h"
#include "display/display.h"
#include "display/marker.h"
#include "platform/artwork.h"
#include "platform/display_port.h"
#include "platform/http_curl.h"
#include "platform/platform.h"
#include "ui/keys.h"
#include "ui/keys_viewer.h"
#include "platform/raise_listener.h"
#include "ui/player_mpv.h"
#include "ui/ui.h"

typedef struct cli_options {
    const char *config_path; /* NULL: the XDG default */
    bool check;
    bool files;             /* --check --files (ticket 21) */
    bool help;
    bool paths;             /* the `paths` subcommand */
    const char *share_root; /* paths --share-root; default /var/mnt */
    bool sync_once;         /* dev: fetch the catalog headless, then exit */
    bool display_modes;     /* the `display-modes` subcommand */
    bool keys;              /* the `keys` subcommand */
    bool bench;             /* --bench: the scripted performance run */
} cli_options;

static const char usage_text[] =
    "Usage: bigscreen [--config <path>]\n"
    "       bigscreen --check [--files] [--config <path>]\n"
    "       bigscreen paths [--share-root <dir>] [--config <path>]\n"
    "       bigscreen display-modes\n"
    "       bigscreen keys [--config <path>]\n"
    "\n"
    "  --config <path>  use this config file instead of\n"
    "                   $XDG_CONFIG_HOME/bigscreen/config.toml\n"
    "  --check          run the startup checks and exit non-zero on failure\n"
    "  --files          with --check: open every Movie and Episode file the\n"
    "                   sources list and print the ones that can't be read,\n"
    "                   grouped by reason; never changes anything\n"
    "  paths            suggest [[path_map]] rules for every Sonarr and Radarr\n"
    "                   root folder; never changes the config\n"
    "  --share-root <dir>  where the Media Share is mounted (default /var/mnt)\n"
    "  keys             show each key press at TV size with its kernel code, the\n"
    "                   Action it maps to and a [keys] line to paste; close the\n"
    "                   window to quit (no key does)\n"
    "  display-modes    list the outputs and modes bigscreen can switch between,\n"
    "                   and any display-mode marker left over; changes nothing\n"
    "  --bench          run a scripted tour of the real window (idle, scrolling,\n"
    "                   cross-fades, pages, hidden), print per-phase frame timing\n"
    "                   against the bars and write bigscreen-bench.json; exits\n"
    "                   non-zero if a bar fails (needs a synced catalog)\n"
    "  --sync-once      fetch the Radarr catalog into the local catalog, then\n"
    "                   exit without opening the window (for development)\n"
    "  --help           show this help\n";

static bool parse_args(int argc, char **argv, cli_options *opt)
{
    *opt = (cli_options){0};
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--check") == 0) {
            opt->check = true;
        } else if (strcmp(a, "--files") == 0) {
            opt->files = true;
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
        } else if (strcmp(a, "--bench") == 0) {
            opt->bench = true;
        } else if (strcmp(a, "--sync-once") == 0) {
            opt->sync_once = true;
        } else if (strcmp(a, "paths") == 0 && i == 1) {
            opt->paths = true;
        } else if (strcmp(a, "display-modes") == 0 && i == 1) {
            opt->display_modes = true;
        } else if (strcmp(a, "keys") == 0 && i == 1) {
            opt->keys = true;
        } else if (strcmp(a, "--share-root") == 0 && opt->paths) {
            if (i + 1 >= argc || !argv[i + 1][0]) {
                fprintf(stderr, "bigscreen: --share-root needs a folder.\n");
                return false;
            }
            opt->share_root = argv[++i];
        } else if (strncmp(a, "--share-root=", 13) == 0 && a[13] && opt->paths) {
            opt->share_root = a + 13;
        } else {
            fprintf(stderr, "bigscreen: unknown option \"%s\".\n", a);
            return false;
        }
    }
    if (opt->files && !opt->check) {
        fprintf(stderr, "bigscreen: --files goes with --check.\n");
        return false;
    }
    if (opt->paths && opt->check) {
        fprintf(stderr, "bigscreen: paths and --check can't be used together.\n");
        return false;
    }
    if (opt->keys && (opt->check || opt->paths || opt->sync_once)) {
        fprintf(stderr, "bigscreen: keys takes only --config.\n");
        return false;
    }
    if (opt->display_modes && argc > 2) {
        fprintf(stderr, "bigscreen: display-modes takes no options.\n");
        return false;
    }
    if (opt->bench && (opt->paths || opt->check || opt->keys || opt->display_modes || opt->sync_once)) {
        fprintf(stderr, "bigscreen: --bench takes only --config.\n");
        return false;
    }
    if (opt->sync_once && (opt->paths || opt->check)) {
        fprintf(stderr, "bigscreen: --sync-once can't be used with paths or --check.\n");
        return false;
    }
    return true;
}

static bool g_bench; /* --bench: handed to the window by run_window */

static const char *env_lookup(const char *name) { return getenv(name); }

/* How this host spells paths: the fs port says (util.h). */
static bs_path_style host_style(void) { return bs_posix_fs()->path_style; }

/* `path` as a person reads it. Free it. */
static char *shown_path(const char *path) { return bs_path_display(host_style(), path); }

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

static int run_check(bs_startup *startup)
{
    bs_startup_run_sources(startup, bs_posix_fs(), bs_curl_http());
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

/* `--check --files` (ticket 21): one group per reason, each path on its
 * own line, then a summary. Exit 1 when anything can't be read. `local`:
 * the paths are this machine's (else as Radarr or Sonarr spell them). */
static void print_group(const char *label, const char *sentence, const bs_ptr_list *paths, bool local)
{
    if (!paths->count)
        return;
    printf("\n✗ %s: %zu %s. %s\n", label, paths->count, paths->count == 1 ? "file" : "files", sentence);
    for (size_t i = 0; i < paths->count; i++) {
        char *shown = local ? shown_path(paths->items[i]) : bs_xstrdup(paths->items[i]);
        printf("  %s\n", shown);
        free(shown);
    }
}

/* A progress line on stderr while --check --files runs (stdout stays the
 * report, for piping). */
static void print_file_progress(void *ctx, size_t checked)
{
    (void)ctx;
    fprintf(stderr, "… %zu files checked\n", checked);
}

static int run_check_files(bs_startup *startup)
{
    const bs_config *config = startup->config_result ? startup->config_result->config : NULL;
    if (!bs_startup_ok(startup) || !config) {
        const bs_check_report *r = &startup->report;
        for (size_t i = 0; i < r->count; i++)
            if (r->items[i].status == BS_CHECK_FAIL)
                printf("✗ %s\n", r->items[i].message);
        printf("\nFix the config first: the files can't be checked without it.\n");
        return BS_EXIT_FAILED;
    }
    printf("Opening every file Radarr and Sonarr list…\n");
    fflush(stdout);
    bs_file_check c;
    bs_file_check_run(config, bs_posix_fs(), bs_curl_http(), print_file_progress, NULL, &c);
    for (size_t i = 0; i < c.source_errors.count; i++)
        printf("✗ %s\n", (const char *)c.source_errors.items[i]);
    size_t total = c.movie_files + c.episode_files;
    printf("Checked %zu %s (%zu Movie, %zu Episode).\n", total, total == 1 ? "file" : "files", c.movie_files,
           c.episode_files);
    print_group("Not found", "The Media Share doesn't have these. Check the path mapping, Radarr or Sonarr.",
                &c.not_found, true);
    print_group("Permission denied", "bigscreen isn't allowed to read these. Check their permissions on the NAS.",
                &c.permission_denied, true);
    print_group("Read error", "The Media Share couldn't read these.", &c.read_error, true);
    print_group("No path mapping", "No [[path_map]] rule covers these. Run bigscreen paths to add one.", &c.unmapped,
                false);
    size_t bad = bs_file_check_failures(&c) + c.unmapped.count;
    if (bad)
        printf("\n%zu of %zu %s can't be played.\n", bad, total, total == 1 ? "file" : "files");
    else if (!c.source_errors.count)
        printf("\nEvery file is readable.\n");
    int rc = bad || c.source_errors.count ? BS_EXIT_FAILED : BS_EXIT_OK;
    bs_file_check_clear(&c);
    return rc;
}

/* A TOML string: literal ('...') when it holds backslashes, so Windows
 * paths stay readable; basic ("...") otherwise. */
static void print_toml_string(const char *s)
{
    if (strchr(s, '\\') && !strchr(s, '\'') && !strchr(s, '\n')) {
        printf("'%s'", s);
        return;
    }
    putchar('"');
    for (const char *p = s; *p; p++) {
        if (*p == '"' || *p == '\\')
            printf("\\%c", *p);
        else if (*p == '\n')
            fputs("\\n", stdout);
        else if (*p == '\t')
            fputs("\\t", stdout);
        else
            putchar(*p);
    }
    putchar('"');
}

static const char *source_name(bs_source_scope s) { return s == BS_SOURCE_SONARR ? "Sonarr" : "Radarr"; }
static const char *source_key(bs_source_scope s) { return s == BS_SOURCE_SONARR ? "sonarr" : "radarr"; }

static int run_paths(const bs_paths *paths, const bs_startup *startup, const char *config_path, const char *share_root)
{
    const bs_check_report *r = &startup->report;
    const bs_config *config = startup->config_result ? startup->config_result->config : NULL;
    if (!config) {
        /* Needs setting up, or the config doesn't parse: the Catalog
         * Sources can't be asked without their url and key. */
        for (size_t i = 0; i < r->count; i++)
            if (r->items[i].status == BS_CHECK_FAIL)
                printf("✗ %s\n", r->items[i].message);
        return BS_EXIT_FAILED;
    }

    bs_path_suggestions *s = bs_path_suggest(config, bs_posix_fs(), bs_curl_http(), share_root);
    char *root = shown_path(share_root);
    size_t missing = 0;
    for (size_t i = 0; i < s->problems.count; i++)
        printf("✗ %s\n", (const char *)s->problems.items[i]);
    for (size_t i = 0; i < s->count; i++) {
        const bs_path_suggestion *it = &s->items[i];
        const char *name = source_name(it->source);
        char *to = it->to ? shown_path(it->to) : NULL;
        if (to && it->by_name)
            printf("✓ %s root folder %s looks like %s (matched by folder name; it has no files yet).\n", name,
                   it->root_folder, to);
        else if (to)
            printf("✓ %s root folder %s is %s on this machine.\n", name, it->root_folder, to);
        else {
            missing++;
            printf("✗ %s root folder %s wasn't found under %s (looked for \"%s\").\n", name, it->root_folder,
                   root, it->looked_for);
        }
        free(to);
    }
    if (s->search_cut_short)
        printf("! The search stopped after %d folders. Pass a --share-root closer to the media.\n",
               BS_PATHS_SEARCH_MAX_DIRS);

    if (s->count) {
        char *shown = bs_paths_display(paths, host_style(), config_path);
        printf("\nbigscreen never changes the config itself. Paste these rules into %s,\n"
               "replacing any [[path_map]] rules there, then run bigscreen --check:\n",
               shown);
        free(shown);
        for (size_t i = 0; i < s->count; i++) {
            const bs_path_suggestion *it = &s->items[i];
            const char *c = it->to ? "" : "#";
            putchar('\n');
            if (!it->to)
                printf("# %s root folder %s wasn't found under %s: set to by hand.\n", source_name(it->source),
                       it->root_folder, root);
            printf("%s[[path_map]]\n%sfrom = ", c, c);
            print_toml_string(it->from);
            printf("\n%sto = ", c);
            char *to = shown_path(it->to ? it->to : "");
            print_toml_string(to);
            free(to);
            printf("\n%ssource = \"%s\"\n", c, source_key(it->source));
        }
    }
    free(root);
    int rc = (missing || s->problems.count) ? BS_EXIT_FAILED : BS_EXIT_OK;
    BS_LOG_I("paths", "%zu root folders, %zu not found, %zu problems", s->count, missing, s->problems.count);
    bs_path_suggestions_free(s);
    return rc;
}

/* `display-modes`: what the Display Mode Switcher sees, read-only. For
 * checking a machine (linuxbox) before and after a switch. */
static int run_display_modes(const bs_paths *paths)
{
    char *error = NULL;
    bs_display *d = bs_display_connect(NULL, &error);
    if (!d) {
        printf("bigscreen %s: no refresh-rate switching.\n", error);
        free(error);
        return BS_EXIT_FAILED;
    }
    printf("Output management: %s\n", bs_display_backend_label(d));
    const char *wanted = getenv("BIGSCREEN_OUTPUT");
    bs_display_output chosen;
    bool have_chosen = bs_display_output_find(d, wanted, &chosen);
    char chosen_name[BS_DISPLAY_NAME_MAX] = "";
    if (have_chosen)
        snprintf(chosen_name, sizeof chosen_name, "%s", chosen.name);
    size_t n = bs_display_output_count(d);
    for (size_t i = 0; i < n; i++) {
        bs_display_output o;
        if (!bs_display_output_at(d, i, &o))
            continue;
        bool is_chosen = have_chosen && strcmp(o.name, chosen_name) == 0;
        printf("\n%s%s%s%s, %s", o.name[0] ? o.name : "(unnamed)", o.description[0] ? " (" : "", o.description,
               o.description[0] ? ")" : "", o.enabled ? "enabled" : "disabled");
        if (o.has_priority)
            printf(", priority %u", o.priority);
        printf("%s\n", is_chosen ? ": bigscreen switches this one" : "");
        for (size_t m = 0; m < o.mode_count; m++) {
            const bs_display_mode_info *mi = &o.modes[m];
            printf("  %5d x %-5d @ %8.3f Hz%s%s\n", (int)mi->width, (int)mi->height, mi->refresh_mhz / 1000.0,
                   (int)m == o.current ? "  current" : "", mi->preferred ? "  preferred" : "");
        }
        if (is_chosen && o.current >= 0) {
            const bs_display_mode_info *cur = &o.modes[o.current];
            static const struct {
                const char *label;
                int32_t mhz;
            } rates[] = {{"23.976", 23976}, {"24", 24000}, {"25", 25000}, {"29.97", 29970},
                         {"50", 50000},     {"59.94", 59940}, {"60", 60000}};
            printf("  Rates bigscreen can switch to at %dx%d:", (int)cur->width, (int)cur->height);
            for (size_t r = 0; r < sizeof rates / sizeof rates[0]; r++) {
                int k = bs_display_pick_mode(o.modes, o.mode_count, cur->width, cur->height, rates[r].mhz);
                printf(" %s %s", rates[r].label, k >= 0 ? "yes" : "no");
                if (r + 1 < sizeof rates / sizeof rates[0])
                    putchar(',');
            }
            putchar('\n');
        }
    }
    if (!n)
        printf("\nNo outputs listed.\n");
    if (bs_display_backend_of(d) == BS_DISPLAY_BACKEND_NONE)
        printf("\nThis compositor can't switch modes: bigscreen plays at the current rate.\n");
    char *marker = bs_display_marker_path(paths->dirs.cache);
    bs_display_marker mk;
    int err = bs_display_marker_read(marker, &mk);
    if (err == ENOENT)
        printf("\nDisplay-mode marker: none (%s)\n", marker);
    else if (err)
        printf("\nDisplay-mode marker: %s is unreadable (%s); the next start deletes it\n", marker, strerror(err));
    else
        printf("\nDisplay-mode marker: %s, put %s back to %dx%d@%.3f Hz. bigscreen restores it when it exits, "
               "or at the next start.\n",
               marker, mk.output[0] ? mk.output : "the default output", (int)mk.width, (int)mk.height,
               mk.refresh_mhz / 1000.0);
    free(marker);
    bs_display_disconnect(d);
    return BS_EXIT_OK;
}

/* Where the shipped font is: $BIGSCREEN_DATA_DIR (a Flatpak or dev
 * override), next to the binary (<prefix>/bin -> <prefix>/share/bigscreen),
 * the configured datadir, then the source tree for a dev build. */
static char *find_font_dir(void)
{
    char *candidates[4] = {0};
    int n = 0;
    const char *env = getenv("BIGSCREEN_DATA_DIR");
    if (env && env[0])
        candidates[n++] = bs_path_join(host_style(), env, "fonts");
    char exe[4096];
    ssize_t len = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (len > 0) {
        exe[len] = '\0';
        char *bin = bs_path_dirname(host_style(), exe);
        candidates[n++] = bs_xasprintf("%s/../share/bigscreen/fonts", bin);
        free(bin);
    }
    candidates[n++] = bs_path_join(host_style(), BS_DATADIR, "fonts");
    candidates[n++] = bs_path_join(host_style(), BS_SOURCE_ASSETS_DIR, "fonts");
    char *found = NULL;
    for (int i = 0; i < n; i++) {
        char *probe = bs_path_join(host_style(), candidates[i], "Inter-Regular.ttf");
        if (!found && access(probe, R_OK) == 0)
            found = bs_xstrdup(candidates[i]);
        free(probe);
        free(candidates[i]);
    }
    return found;
}

/* `keys`: a plain window that shows every press, so a remote can be mapped.
 * Needs no config, takes no lock and starts no supervisor. */
static int run_keys(const char *config_path)
{
    const bs_config_result *cr = NULL;
    bs_config_result *loaded = NULL;
    bs_fs_stat st;
    if (bs_posix_fs()->stat(bs_posix_fs()->self, config_path, &st) == 0) {
        loaded = bs_config_load(bs_posix_fs(), NULL, config_path);
        cr = loaded;
    }
    const bs_config *config = cr ? cr->config : NULL;
    if (cr && !config)
        fprintf(stderr, "bigscreen: the config has errors, so the Actions shown are the defaults.\n");
    bs_input_mapper *mapper = bs_input_mapper_new(config, bs_keys_name_known, NULL);
    char *font_dir = find_font_dir();
    char *error = NULL;
    int rc = BS_EXIT_OK;
    if (!font_dir) {
        fprintf(stderr, "bigscreen: can't find its font (Inter-Regular.ttf).\n");
        rc = BS_EXIT_FAILED;
    } else if (bs_keys_viewer_run(mapper, font_dir, &error) != 0) {
        fprintf(stderr, "%s\n", error ? error : "bigscreen keys failed.");
        rc = BS_EXIT_FAILED;
    }
    free(error);
    free(font_dir);
    bs_input_mapper_free(mapper);
    bs_config_result_free(loaded);
    return rc;
}

/* The window and its loop. Dev aids come from the environment:
 * BIGSCREEN_WINDOWED=1, BIGSCREEN_SCREENSHOT=<file.png>,
 * BIGSCREEN_ACTIONS=<down,right,...>, BIGSCREEN_SCREENSHOT_DELAY_MS=<ms>,
 * BIGSCREEN_WINDOW_SIZE=<w>x<h> (a fixed-size window of that many
 * framebuffer pixels, e.g. 1920x1080 for a true 16:9 frame; implies
 * BIGSCREEN_WINDOWED, and the window manager can't maximise or tile it). */
static int run_window(bs_core *core, const char *font_dir, bs_artwork *artwork, const char *art_dir,
                      bs_mpv_player *player, bs_display_adapter *display, bs_raise_listener *raise,
                      bs_core *(*restart)(void *ctx, bs_core *old), void *restart_ctx)
{
    const char *windowed = getenv("BIGSCREEN_WINDOWED");
    const char *delay = getenv("BIGSCREEN_SCREENSHOT_DELAY_MS");
    bs_ui_options ui = {
        .font_dir = font_dir,
        .windowed = windowed && windowed[0] && strcmp(windowed, "0") != 0,
        .bench = g_bench,
        .screenshot_path = getenv("BIGSCREEN_SCREENSHOT"),
        .actions = getenv("BIGSCREEN_ACTIONS"),
        .screenshot_delay_ms = delay && delay[0] ? atof(delay) : -1,
        .artwork = artwork,
        .art_dir = art_dir,
        .player = player,
        .restart = restart,
        .restart_ctx = restart_ctx,
        .display = display,
        .raise = raise,
    };
    if (ui.screenshot_path && !ui.screenshot_path[0])
        ui.screenshot_path = NULL;
    const char *size = getenv("BIGSCREEN_WINDOW_SIZE");
    if (size && size[0]) {
        int w = 0, h = 0;
        char tail;
        if (sscanf(size, "%dx%d%c", &w, &h, &tail) == 2 && w >= 64 && h >= 64 && w <= 16384 && h <= 16384) {
            ui.window_w = w;
            ui.window_h = h;
            ui.windowed = true;
        } else {
            BS_LOG_W("app", "BIGSCREEN_WINDOW_SIZE=%s is not <width>x<height> in pixels; ignored", size);
        }
    }
    char *error = NULL;
    int rc = bs_ui_run(core, &ui, &error) == 0 ? BS_EXIT_OK : BS_EXIT_FAILED;
    if (error) {
        BS_LOG_E("app", "%s", error);
        printf("%s\n", error);
        free(error);
    }
    return rc;
}

static void deliver_http(void *ctx, uint64_t id, bs_http_response *response)
{
    bs_core_on_http_response(ctx, id, response);
}

/* --sync-once (dev): the startup light sync with no window, then the art it
 * asks for, then exit. Uses the same asynchronous port as the window, waiting
 * where the loop would sleep. */
static void sync_headless(bs_core *core, bs_artwork *artwork)
{
    bs_core_tick(core); /* starts the startup light sync */
    for (;;) {
        bs_curl_http_wait();
        if (!bs_curl_http_drain(deliver_http, core))
            break;
    }
    if (artwork)
        bs_artwork_wait_idle(artwork);
}

/* What the window needs to start over: Try again on the Error page re-runs
 * startup from the top (the config is read again, so it can be fixed over
 * SSH) and swaps in a new core, keeping the window. */
typedef struct app {
    const bs_paths *paths;
    const char *config_path;
    bs_startup **startup; /* replaced on each restart */
    bs_ports ports;
    bs_core *core;        /* the current one */
} app;

static void log_report(const bs_startup *startup)
{
    const bs_check_report *r = &startup->report;
    for (size_t i = 0; i < r->count; i++) {
        if (r->items[i].status == BS_CHECK_FAIL)
            BS_LOG_E("startup", "%s", r->items[i].message);
        else if (r->items[i].status == BS_CHECK_WARN)
            BS_LOG_W("startup", "%s", r->items[i].message);
    }
}

/* The real core when startup passed, else the Error page. The checks that
 * need the network and the Media Share run in the background, after the
 * first screen. */
static bs_core *app_open_core(app *a)
{
    return bs_core_open_for_startup(*a->startup, &a->ports, &a->paths->dirs, true);
}

static bs_core *app_restart(void *ctx, bs_core *old)
{
    app *a = ctx;
    bs_core_close(old);
    a->core = NULL;
    bs_startup_free(*a->startup);
    *a->startup = bs_startup_run_blocking(bs_posix_fs(), a->paths, a->config_path);
    const bs_config_result *cr = (*a->startup)->config_result;
    if (cr && cr->config)
        bs_log_set_level(cr->config->log_level);
    log_report(*a->startup);
    a->core = app_open_core(a);
    return a->core;
}

static int run_app_with(const bs_paths *paths, bs_startup **startup, const char *config_path, bool sync_once,
                        bs_display_adapter *display, bs_raise_listener **raise_slot)
{
    bs_raise_listener *raise = *raise_slot;
    log_report(*startup);
    if (!bs_startup_ok(*startup)) {
        /* The window shows these on the Error page; they also go to the
         * terminal and the log, for SSH and for the no-display case. */
        const bs_check_report *r = &(*startup)->report;
        for (size_t i = 0; i < r->count; i++)
            if (r->items[i].status == BS_CHECK_FAIL)
                printf("%s\n", r->items[i].message);
        if (sync_once)
            return BS_EXIT_FAILED;
    }

    char *font_dir = find_font_dir();
    if (!font_dir && !sync_once) {
        const char *msg = "bigscreen can't find its font (Inter-Regular.ttf); reinstall bigscreen.";
        BS_LOG_E("app", "%s", msg);
        printf("%s\n", msg);
        return BS_EXIT_FAILED;
    }
    /* The Artwork Pipeline: art in <cache>/art, title cards in Inter. */
    char *art_dir = bs_path_join(host_style(), paths->dirs.cache, "art");
    char *title_font = font_dir ? bs_path_join(host_style(), font_dir, "Inter-SemiBold.ttf") : NULL;
    bs_artwork *artwork = bs_artwork_create(&(bs_artwork_options){.art_dir = art_dir, .font_path = title_font});
    /* libmpv starts on the first Play, inside the window (player_mpv.h). */
    bs_mpv_player *player = sync_once ? NULL : bs_mpv_player_create(font_dir);

    /* HTTP is asynchronous (the network thread; answers are drained into
     * the core by the loop, or by sync_headless). */
    app a = {
        .paths = paths,
        .config_path = config_path,
        .startup = startup,
        .ports =
            {
                .clock = bs_posix_clock(),
                .fs = bs_posix_fs(),
                .http = bs_curl_http(),
                .artwork = artwork ? bs_artwork_port_of(artwork) : NULL,
                .player = player ? bs_mpv_player_port(player) : NULL,
                .display = display ? bs_display_adapter_port(display) : NULL,
            },
    };
    /* --sync-once is headless: no background checks, no probes. */
    a.core = sync_once ? bs_core_open_for_startup(*startup, &a.ports, &paths->dirs, false) : app_open_core(&a);

    int rc = BS_EXIT_FAILED;
    if (a.core && sync_once) {
        sync_headless(a.core, artwork);
        BS_LOG_I("app", "--sync-once: catalog and art synced, exiting");
        rc = BS_EXIT_OK;
    } else if (a.core) {
        rc = run_window(a.core, font_dir, artwork, art_dir, player, display, raise, app_restart, &a);
    }
    /* The window is gone and the Resume Point saved. Put the display back,
     * then tell the Supervisor and let go of the lock and socket before the
     * teardown below, which can block in the kernel for minutes on a hung
     * Media Share (ADR 0006's amendment, ticket 28). */
    bs_display_adapter_settle(display);
    bs_raise_listener_stop(raise);
    *raise_slot = NULL;
    BS_LOG_D("app", "closing: display put back, letting go of the lock and socket");
    bs_supervisor_closing();
    /* Stops the network thread first (its callbacks reach the artwork
     * workers), then the workers, then the core they were feeding (the one
     * Try again may have replaced). */
    bs_artwork_destroy(artwork);
    bs_core_close(a.core);
    bs_mpv_player_destroy(player);
    free(title_font);
    free(art_dir);
    free(font_dir);
    return rc;
}

static int run_app(const bs_paths *paths, bs_startup **startup, const char *config_path, bool sync_once)
{
    /* The Display Mode Switcher first: it puts back a mode a killed run
     * left switched (ADR 0006's backstop), even before the checks. Dev:
     * $BIGSCREEN_OUTPUT names the output to switch. */
    bs_display_adapter *display =
        sync_once ? NULL : bs_display_adapter_create(paths->dirs.cache, getenv("BIGSCREEN_OUTPUT"));
    /* Under the Supervisor: second launches ask this window to raise. */
    bs_raise_listener *raise = sync_once ? NULL : bs_raise_listener_start(bs_supervisor_listen_fd());
    int rc = run_app_with(paths, startup, config_path, sync_once, display, &raise);
    bs_raise_listener_stop(raise); /* an early return left it running */
    bs_display_adapter_destroy(display); /* waits for a restore in flight */
    return rc;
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
    bs_input_set_key_name_known(bs_keys_name_known); /* [keys] validation asks SDL's tables; no video needed */

    g_bench = opt.bench;
    bs_log_file_sink sink = {0};
    bs_log_file_sink_install(&sink);

    bs_paths paths;
    if (!bs_paths_from_env(env_lookup, &paths)) {
        BS_LOG_E("startup", "HOME isn't set and neither are the XDG_*_HOME variables, so bigscreen doesn't know where its files go. Set HOME.");
        return BS_EXIT_FAILED;
    }
    /* --config and --share-root as the admin wrote them, in the core's form. */
    char *config_path = bs_path_internal(host_style(), opt.config_path ? opt.config_path : paths.config_file);
    char *share_root = bs_path_internal(host_style(), opt.share_root ? opt.share_root : "/var/mnt");
    if (opt.keys) {
        /* Needs no config, no lock, no supervisor. */
        int rc = run_keys(config_path);
        free(share_root);
        free(config_path);
        bs_paths_free(&paths);
        bs_log_set_sink(NULL, NULL);
        return rc;
    }
    if (opt.display_modes) {
        /* Needs no config. */
        int rc = run_display_modes(&paths);
        free(share_root);
        free(config_path);
        bs_paths_free(&paths);
        bs_log_set_sink(NULL, NULL);
        return rc;
    }

    bs_startup *startup = bs_startup_run_blocking(bs_posix_fs(), &paths, config_path);
    open_log(&sink, &paths, startup);
    {
        char *shown = bs_paths_display(&paths, host_style(), config_path); /* host names in the Flatpak (ticket 25) */
        BS_LOG_I("startup", "bigscreen %s, config %s", BS_VERSION, shown);
        free(shown);
    }

    int rc = opt.paths   ? run_paths(&paths, startup, config_path, share_root)
             : opt.check && opt.files ? run_check_files(startup)
             : opt.check ? run_check(startup)
                         : run_app(&paths, &startup, config_path, opt.sync_once);

    bs_startup_free(startup);
    free(share_root);
    free(config_path);
    bs_paths_free(&paths);
    bs_curl_http_cleanup();
    bs_log_file_sink_close(&sink);
    bs_log_set_sink(NULL, NULL);
    return rc;
}
