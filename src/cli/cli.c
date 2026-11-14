#include "cli/cli.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/app_os.h"
#include "cli/bs_build_info.h"
#include "cli/shares_check.h"
#include "core/core.h"
#include "core/display_rules.h"
#include "core/file_check.h"
#include "core/log.h"
#include "core/path_suggest.h"
#include "core/paths.h"
#include "core/startup.h"
#include "core/tunables.h"
#include "core/util.h"
#include "platform/art_store.h"
#include "platform/artwork.h"
#include "platform/http_curl.h"
#include "platform/platform.h"
#include "platform/share_roots_os.h"
#include "platform/switches.h"
#include "ui/bench_player.h"
#include "ui/cold_start.h"
#include "ui/keys.h"
#include "ui/keys_viewer.h"
#include "ui/mono.h"
#include "ui/ui.h"

typedef struct cli_options {
    const char *config_path; /* NULL: the XDG default */
    bool check;
    bool files;             /* --check --files (ticket 21) */
    bool help;
    bool version;           /* --version */
    bool paths;             /* the `paths` subcommand */
    const char *share_root; /* paths --share-root; NULL: share_roots_os.h finds them */
    bool sync_once;         /* dev: fetch the catalog headless, then exit */
    bool display_modes;     /* the `display-modes` subcommand */
    bool keys;              /* the `keys` subcommand */
    bool bench;             /* --bench: the scripted performance run */
} cli_options;

/* The help, in two halves around the default config path, which differs
 * by OS (usage() puts it in). */
/* What this build is: the version, the commit BUILD.txt states, the
 * day it was built (meson/build-commit.sh) and the Meson build type
 * (src/cli/meson.build). The first log line and --version both say it,
 * so a stale install or a debug build shows (ticket 58, BT-1). */
#define BS_BUILD BS_VERSION " (commit " BS_BUILD_COMMIT ", built " BS_BUILD_DATE ", " BS_BUILD_TYPE ")"

static const char usage_head[] =
    "Usage: bigscreen [--config <path>]\n"
    "       bigscreen --check [--files] [--config <path>]\n"
    "       bigscreen paths [--share-root <dir>] [--config <path>]\n"
    "       bigscreen display-modes\n"
    "       bigscreen keys [--config <path>]\n"
    "       bigscreen --version\n"
    "\n"
    "  --config <path>  use this config file instead of\n";
static const char usage_tail[] =
    "  --check          run the startup checks and exit non-zero on failure\n"
    "  --files          with --check: open every Movie and Episode file the\n"
    "                   sources list and print the ones that can't be read,\n"
    "                   grouped by reason; never changes anything\n"
    "  paths            suggest [[path_map]] rules for every Sonarr and Radarr\n"
    "                   root folder; never changes the config\n"
    "  --share-root <dir>  where to search for the Media Share instead (by default\n"
    "                   /var/mnt on Linux; on Windows the mapped drives and the\n"
    "                   Sonarr and Radarr hosts' shares); a drive letter or UNC\n"
    "                   path on Windows\n"
    "  keys             show each key press at TV size with its kernel code, the\n"
    "                   Action it maps to and a [keys] line to paste; close the\n"
    "                   window to quit (no key does)\n"
    "  display-modes    list the outputs and modes bigscreen can switch between,\n"
    "                   and any display-mode marker left over; changes nothing\n"
    "  --bench          run a scripted tour of the real window (idle, scrolling,\n"
    "                   cross-fades, pages, hidden), print per-phase frame timing\n"
    "                   against the bars and write bigscreen-bench.json; exits\n"
    "                   non-zero if a bar fails (needs a synced catalog)\n"
    "  --sync-once      sync the Sonarr and Radarr catalogs into the local catalog\n"
    "                   and fetch their art, then exit without opening the window\n"
    "                   (for development)\n"
    "  --version        print the version, commit and build date\n"
    "  --help           show this help\n";

static bs_path_style host_style(void);

static void usage(FILE *to)
{
    fputs(usage_head, to);
    fputs(host_style() == BS_PATH_WINDOWS ? "                   %APPDATA%\\bigscreen\\config.toml\n"
                                          : "                   $XDG_CONFIG_HOME/bigscreen/config.toml\n",
          to);
    fputs(usage_tail, to);
}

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
        } else if (strcmp(a, "--version") == 0) {
            opt->version = true;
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

static bool g_bench; /* --bench: handed to the window (app_os.h) */
static bool g_fake_player; /* dev: BIGSCREEN_DEV_FAKE_PLAYER=1 (bench_player.h) */

/* SDL's answers about key names, asked on the main thread only. The
 * [keys] check asks for every configured name before SDL starts; the core
 * then opens on its own thread while SDL starts on the main one (ticket
 * 27), and its Input Mapper gets the same answers from here instead of
 * asking SDL from that thread. Written on the main thread only. */
typedef struct key_answer {
    char *name;
    bool known;
} key_answer;

static struct {
    pthread_t main_thread;
    key_answer *items;
    size_t count, cap;
} key_names;

static bool key_name_known(const char *name)
{
    for (size_t i = 0; i < key_names.count; i++)
        if (strcmp(key_names.items[i].name, name) == 0)
            return key_names.items[i].known;
    if (!pthread_equal(pthread_self(), key_names.main_thread))
        return true; /* never asked before: keep the binding rather than ask SDL from here */
    bool known = bs_keys_name_known(name);
    if (key_names.count == key_names.cap) {
        key_names.cap = key_names.cap ? key_names.cap * 2 : 16;
        key_names.items = bs_xrealloc(key_names.items, key_names.cap * sizeof *key_names.items);
    }
    key_names.items[key_names.count++] = (key_answer){bs_xstrdup(name), known};
    return known;
}

static void key_names_clear(void)
{
    for (size_t i = 0; i < key_names.count; i++)
        free(key_names.items[i].name);
    free(key_names.items);
    key_names.items = NULL;
    key_names.count = key_names.cap = 0;
}

/* How this host spells paths: the fs port says (util.h). */
static bs_path_style host_style(void) { return bs_host_fs()->path_style; }

/* `path` as a person reads it. Free it. */
static char *shown_path(const char *path) { return bs_path_display(host_style(), path); }

/* Opens the log file (best effort; --check reports an unwritable dir). */
static void open_log(bs_log_file_sink *sink, const bs_paths *paths, const bs_startup *startup)
{
    const bs_config_result *cr = startup->config_result;
    if (cr && cr->config)
        bs_log_set_level(cr->config->log_level);
    const bs_fs_port *fs = bs_host_fs();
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
    bs_startup_run_sources(startup, bs_host_fs(), bs_curl_http());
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
    bs_file_check_run(config, bs_host_fs(), bs_curl_http(), print_file_progress, NULL, &c);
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

static bool is_control(unsigned char c) { return c < 0x20 || c == 0x7f; }

static bool has_control(const char *s)
{
    for (; *s; s++)
        if (is_control((unsigned char)*s))
            return true;
    return false;
}

/* `s` for a line of prose: control characters (a CR, an ESC sequence from a
 * Catalog Source's folder name) show as '?'. Free it. */
static char *plain(const char *s)
{
    char *out = bs_xstrdup(s);
    for (char *q = out; *q; q++)
        if (is_control((unsigned char)*q))
            *q = '?';
    return out;
}

/* A TOML string: literal ('...') when it holds backslashes, so Windows
 * paths stay readable; basic ("...") otherwise, with every control
 * character escaped. */
static void print_toml_string(const char *s)
{
    if (strchr(s, '\\') && !strchr(s, '\'') && !has_control(s)) {
        printf("'%s'", s);
        return;
    }
    char *quoted = bs_toml_basic_string(s);
    fputs(quoted, stdout);
    free(quoted);
}

static const char *source_name(bs_source_scope s) { return s == BS_SOURCE_SONARR ? "Sonarr" : "Radarr"; }
static const char *source_key(bs_source_scope s) { return s == BS_SOURCE_SONARR ? "sonarr" : "radarr"; }

/* "Z: = \\nas\media, \\nas\tv": the roots in search order, as a person
 * reads them. Free it. */
static char *searched_list(const bs_share_roots *roots)
{
    char *list = bs_xstrdup("");
    for (size_t i = 0; i < roots->count; i++) {
        const bs_share_root *r = &roots->items[i];
        char *path = shown_path(r->path);
        char *next = r->label ? bs_xasprintf("%s%s%s = %s", list, i ? ", " : "", r->label, path)
                              : bs_xasprintf("%s%s%s", list, i ? ", " : "", path);
        free(path);
        free(list);
        list = next;
    }
    return list;
}

/* "under /var/mnt" (one root) or "in the searched shares". Free it. */
static char *searched_where(const bs_share_roots *roots)
{
    if (!roots->count)
        return bs_xstrdup("(nothing was searched)");
    if (roots->count > 1)
        return bs_xstrdup("in the searched shares");
    char *path = shown_path(roots->items[0].path);
    char *where = bs_xasprintf("under %s", path);
    free(path);
    return where;
}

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

    /* --share-root replaces the platform's list on every OS. */
    bs_share_roots roots = {0};
    if (share_root) {
        bs_share_roots_os_given(share_root, &roots);
    } else {
        bs_ptr_list hosts = {0};
        bs_path_suggest_hosts(config, &hosts);
        bs_share_roots_os_find((const char *const *)hosts.items, hosts.count, &roots);
        bs_ptr_list_clear(&hosts, free);
    }
    bs_path_suggestions *s = bs_path_suggest(config, bs_host_fs(), bs_curl_http(), &roots);
    bs_share_roots_clear(&roots);

    char *list = searched_list(&s->searched);
    if (s->searched.count)
        printf("Searched: %s\n", list);
    else
        printf("Searched: nothing (no share root was found).\n");
    free(list);
    for (size_t i = 0; i < s->skipped.count; i++)
        printf("— %s\n", (const char *)s->skipped.items[i]);
    char *where = searched_where(&s->searched);
    size_t missing = 0, rules = 0;
    for (size_t i = 0; i < s->problems.count; i++)
        printf("✗ %s\n", (const char *)s->problems.items[i]);
    for (size_t i = 0; i < s->count; i++) {
        const bs_path_suggestion *it = &s->items[i];
        const char *name = source_name(it->source);
        char *to = it->to ? shown_path(it->to) : NULL;
        char *to_p = to ? plain(to) : NULL, *root_p = plain(it->root_folder), *looked_p = plain(it->looked_for);
        rules++; /* an as-is folder gets an identity rule: Path Mapping never passes a path through */
        if (it->as_is)
            printf("✓ %s root folder %s is the same path on this machine.\n", name, root_p);
        else if (to && it->by_name)
            printf("✓ %s root folder %s looks like %s (matched by folder name; it has no files yet).\n", name,
                   root_p, to_p);
        else if (to)
            printf("✓ %s root folder %s is %s on this machine.\n", name, root_p, to_p);
        else {
            missing++;
            printf("✗ %s root folder %s wasn't found %s (looked for \"%s\").\n", name, root_p, where, looked_p);
        }
        free(to);
        free(to_p);
        free(root_p);
        free(looked_p);
    }
    if (s->search_cut_short)
        printf("! The search stopped after %d folders. Pass a --share-root closer to the media.\n",
               BS_PATHS_SEARCH_MAX_DIRS);

    if (rules) {
        char *shown = bs_paths_display(paths, host_style(), config_path);
        printf("\nbigscreen never changes the config itself. Paste these rules into %s,\n"
               "replacing any [[path_map]] rules there, then run bigscreen --check:\n",
               shown);
        free(shown);
        for (size_t i = 0; i < s->count; i++) {
            const bs_path_suggestion *it = &s->items[i];
            const char *c = it->to ? "" : "#";
            putchar('\n');
            if (!it->to) {
                char *root_p = plain(it->root_folder);
                printf("# %s root folder %s wasn't found %s: set to by hand.\n", source_name(it->source), root_p,
                       where);
                free(root_p);
            }
            printf("%s[[path_map]]\n%sfrom = ", c, c);
            print_toml_string(it->from);
            printf("\n%sto = ", c);
            char *to = shown_path(it->to ? it->to : "");
            print_toml_string(to);
            free(to);
            if (it->drive)
                printf(" # %s on this PC", it->drive);
            printf("\n%ssource = \"%s\"\n", c, source_key(it->source));
        }
    }
    free(where);
    int rc = (missing || s->problems.count) ? BS_EXIT_FAILED : BS_EXIT_OK;
    BS_LOG_I("paths", "%zu root folders, %zu not found, %zu problems, %zu shares skipped", s->count, missing,
             s->problems.count, s->skipped.count);
    bs_path_suggestions_free(s);
    return rc;
}

/* Where the shipped font is: $BIGSCREEN_DATA_DIR (a Flatpak or dev
 * override), the data root next to the binary (the exe's folder on Windows,
 * <prefix>/share/bigscreen on Linux), the datadir compiled in (Linux), then
 * the source tree for a dev build. */
static char *find_font_dir(void)
{
    char *candidates[4] = {0};
    int n = 0;
    const char *env = bs_switch_text("BIGSCREEN_DATA_DIR");
    if (env) {
        char *root = bs_path_internal(host_style(), env);
        candidates[n++] = bs_path_join(host_style(), root, "fonts");
        free(root);
    }
    char *next_to_binary = bs_data_root_next_to_binary();
    if (next_to_binary)
        candidates[n++] = bs_path_join(host_style(), next_to_binary, "fonts");
    free(next_to_binary);
    if (bs_data_root_installed())
        candidates[n++] = bs_path_join(host_style(), bs_data_root_installed(), "fonts");
    candidates[n++] = bs_path_join(host_style(), BS_SOURCE_ASSETS_DIR, "fonts");
    char *found = NULL;
    const bs_fs_port *fs = bs_host_fs();
    for (int i = 0; i < n; i++) {
        char *probe = bs_path_join(host_style(), candidates[i], "Inter-Regular.ttf");
        if (!found && fs->probe_readable(fs->self, probe) == 0)
            found = bs_xstrdup(candidates[i]);
        free(probe);
        free(candidates[i]);
    }
    return found;
}

/* `keys`: a plain window that shows every press, so a remote can be mapped.
 * Needs no config, takes no lock and starts no supervisor. */
static int run_keys(const char *config_path, const char *home)
{
    const bs_config_result *cr = NULL;
    bs_config_result *loaded = NULL;
    bs_fs_stat st;
    if (bs_host_fs()->stat(bs_host_fs()->self, config_path, &st) == 0) {
        loaded = bs_config_load(bs_host_fs(), home, NULL, config_path, false);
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

static void deliver_http(void *ctx, uint64_t id, bs_http_response *response)
{
    bs_core_on_http_response(ctx, id, response);
}

/* --sync-once (dev): the startup light sync with no window, then the art it
 * asks for, then exit. Uses the same asynchronous port as the window, waiting
 * where the loop would sleep. True when every Catalog Source's sync was
 * stored (bs_core_sync_ok; *why says what failed otherwise). Art that
 * couldn't be fetched is only logged. */
static bool sync_headless(bs_core *core, bs_artwork *artwork, const char **why)
{
    bs_core_tick(core); /* starts the startup light sync */
    for (;;) {
        bs_curl_http_wait();
        if (!bs_curl_http_drain(deliver_http, core))
            break;
    }
    if (artwork)
        bs_artwork_wait_idle(artwork);
    return bs_core_sync_ok(core, why);
}

/* What the window needs to start over: Try again on the Error page re-runs
 * startup from the top (the config is read again, so it can be fixed over
 * SSH) and swaps in a new core, keeping the window.
 *
 * The first core is opened beside the window (ticket 27): the opener thread
 * checks the dirs and opens the core with Home built, and the shares check
 * (shares_check.h) asks each [[path_map]] folder on the Media Share on its
 * own thread, which can take seconds after the share has idled. The window
 * waits for the opener before its first frame, but never for the shares,
 * at a first launch or at Try again (XC-2): if they fail, the Error page
 * replaces whatever is up when they answer (Home, or an Error page for a
 * config or dir failure, which then gains the share lines). The opener's
 * results are read only once it is joined. */
typedef struct app {
    const bs_paths *paths;
    const char *config_path;
    bs_startup **startup; /* replaced on each restart */
    bs_ports ports;
    bs_core *core;        /* the current one */
    pthread_t opener;
    bool opening;             /* the opener runs or isn't joined yet */
    bs_shares_check *shares;  /* the Media Share's folders, off the loop thread (NULL: not for this run) */
    double config_ms;         /* how long the config and [keys] took (main thread) */
    double os_ms, setup_ms;   /* then app_os.h's start, and the font, art and Player setup */
    /* Loop clock (mono.h): */
    double opener_start_ms, checks_ms, core_ms;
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

/* Failures also go to the terminal (the window shows them on the Error
 * page; this is for SSH and the no-display case). */
static void print_failures(const bs_check_report *r)
{
    for (size_t i = 0; i < r->count; i++)
        if (r->items[i].status == BS_CHECK_FAIL)
            printf("%s\n", r->items[i].message);
}

/* The real core when startup passed, else the Error page. The checks that
 * need the network and the Media Share run in the background, after the
 * first screen. */
static bs_core *app_open_core(app *a)
{
    return bs_core_open_for_startup(*a->startup, &a->ports, &a->paths->dirs, true);
}

/* The shares thread's report is in: the loop asks (app_poll_core). */
static void wake_startup(void) { bs_ui_wake(BS_WAKE_STARTUP); }

static void *opener_main(void *arg)
{
    app *a = arg;
    a->opener_start_ms = bs_mono_ms();
    bs_startup_check_dirs(*a->startup, bs_host_fs(), a->paths);
    a->checks_ms = bs_mono_ms();
    log_report(*a->startup);
    if (!bs_startup_ok(*a->startup))
        print_failures(&(*a->startup)->report);
    a->core = app_open_core(a);
    a->core_ms = bs_mono_ms();
    return NULL;
}

/* The shares' report is in: its lines go to the log (failures to the
 * terminal too) and into the startup. A failure is a blocking one: with
 * `swap`, the Error page replaces the core that opened without them. */
static void finish_shares(app *a, bs_check_report *r, double took_ms, bool swap)
{
    size_t failed = bs_check_report_count(r, BS_CHECK_FAIL);
    BS_LOG_I("startup", "the Media Share's [[path_map]] folders answered in %.0f ms: %zu of %zu failed", took_ms,
             failed, r->count);
    for (size_t i = 0; i < r->count; i++)
        if (r->items[i].status == BS_CHECK_FAIL)
            BS_LOG_E("startup", "%s", r->items[i].message);
    print_failures(r);
    bs_startup_add_shares(*a->startup, r);
    if (failed && swap) {
        BS_LOG_I("startup", "showing the Error page instead");
        bs_core_close(a->core);
        a->core = app_open_core(a);
    }
}

/* The shares' answer, if it is in: into the startup, the log and the
 * terminal; with `swap`, a failure reopens the core as the Error page.
 * Never waits. */
static bool fold_shares(app *a, bool swap)
{
    bs_check_report r = {0};
    double took_ms = 0;
    if (!a->shares || !bs_shares_check_take(a->shares, &r, &took_ms))
        return false;
    finish_shares(a, &r, took_ms, swap);
    bs_check_report_clear(&r); /* emptied by bs_startup_add_shares already */
    return true;
}

/* Joins the opener (once; later calls just return the current core). */
static bs_core *app_await_core(void *ctx)
{
    app *a = ctx;
    if (!a->opening)
        return a->core;
    double t0 = bs_mono_ms();
    pthread_join(a->opener, NULL);
    a->opening = false;
    double waited = bs_mono_ms() - t0;
    bs_cold_mark_at(BS_COLD_CHECKS, a->checks_ms);
    bs_cold_mark_at(BS_COLD_CORE, a->core_ms);
    BS_LOG_I("startup", "checks and core beside the window: config %.0f ms, display and instance %.0f ms, art and "
                        "Player %.0f ms first; then dirs %.0f ms and core %.0f ms on their own thread; the window "
                        "waited %.0f ms for them",
             a->config_ms, a->os_ms, a->setup_ms, a->checks_ms - a->opener_start_ms, a->core_ms - a->checks_ms,
             waited);
    if (!fold_shares(a, true) && a->shares && bs_shares_check_pending(a->shares))
        BS_LOG_I("startup", "the Media Share hasn't answered yet: showing %s meanwhile",
                 bs_startup_ok(*a->startup) ? "Home" : "the Error page without its lines");
    return a->core;
}

/* Late news: the Media Share answered after the first frame. Not in the
 * middle of playback (it can't be playing from a share that failed, but
 * the check might have failed a moment too soon). */
static bs_core *app_poll_core(void *ctx, bs_core *current)
{
    app *a = ctx;
    if (g_fake_player)
        bs_bench_player_poll(current); /* BIGSCREEN_DEV_FAKE_PLAYER's first frame and tracks */
    if (!a->shares)
        return current;
    if (current && bs_core_model(current)->playback.phase != BS_PLAYBACK_OFF)
        return current;
    return fold_shares(a, true) ? a->core : current;
}

/* Try again: the config and dirs at once, the Media Share's folders on the
 * shares thread as at a first launch, so a hung share never freezes the
 * window (XC-2). A check still out for the old startup is left to finish
 * (the checker frees that startup), and the new one waits for it. */
static bs_core *app_restart(void *ctx, bs_core *old)
{
    app *a = ctx;
    bs_core_close(old);
    a->core = NULL;
    if (a->shares)
        bs_shares_check_retire(a->shares, *a->startup);
    else
        bs_startup_free(*a->startup);
    *a->startup = bs_startup_run_config(bs_host_fs(), a->paths, a->config_path);
    const bs_config_result *cr = (*a->startup)->config_result;
    if (cr && cr->config)
        bs_log_set_level(cr->config->log_level);
    if (a->shares && cr && cr->config && cr->config->path_map_count)
        bs_shares_check_start(a->shares, *a->startup);
    bs_startup_check_dirs(*a->startup, bs_host_fs(), a->paths);
    fold_shares(a, false); /* a share that has answered already: no Home for one frame */
    log_report(*a->startup);
    a->core = app_open_core(a);
    return a->core;
}

/* A plain launch (or --sync-once, headless). The OS's surroundings
 * (app_os.h) start first. For --sync-once the checks are done; for the
 * window only the config is (bs_startup_run_config), and the rest of the
 * checks and the core run on their own thread while the window starts
 * (ticket 27): the window waits for them before its first frame, so a
 * failed check still opens on the Error page. */
static int run_app(const bs_paths *paths, bs_startup **startup, const char *config_path, bool sync_once,
                   double config_ms)
{
    double t0 = bs_mono_ms();
    bs_app_os *os = sync_once ? NULL : bs_app_os_start(paths);
    double os_ms = bs_mono_ms() - t0;
    if (sync_once) {
        log_report(*startup);
        if (!bs_startup_ok(*startup)) {
            print_failures(&(*startup)->report);
            return BS_EXIT_FAILED;
        }
    }

    char *font_dir = find_font_dir();
    if (!font_dir && !sync_once) {
        const char *msg = "bigscreen can't find its font (Inter-Regular.ttf); reinstall bigscreen.";
        BS_LOG_E("app", "%s", msg);
        printf("%s\n", msg);
        bs_app_os_free(os);
        return BS_EXIT_FAILED;
    }
    /* The Artwork Pipeline: art in <cache>/art, title cards in Inter. */
    char *art_dir = bs_path_join(host_style(), paths->dirs.cache, "art");
    char *title_font = font_dir ? bs_path_join(host_style(), font_dir, "Inter-SemiBold.ttf") : NULL;
    /* Where the art is kept (ticket 37b's trial): the files, or with
     * BIGSCREEN_EXP_ART_STORE=sqlite also art.v1.db in the cache folder. */
    const char *store_env = bs_switch_text("BIGSCREEN_EXP_ART_STORE");
    bs_art_store_kind store_kind;
    if (!bs_art_store_parse(store_env, &store_kind))
        BS_LOG_W("app", "BIGSCREEN_EXP_ART_STORE=%s is not files, sqlite or pack; the art files serve", store_env);
    bs_art_store *art_store = bs_art_store_open(
        &(bs_art_store_options){.art_dir = art_dir, .store_dir = paths->dirs.cache, .kind = store_kind});
    bs_artwork *artwork = bs_artwork_create(
        &(bs_artwork_options){.art_dir = art_dir, .font_path = title_font, .store = art_store});

    /* HTTP is asynchronous (the network thread; answers are drained into
     * the core by the loop, or by sync_headless). */
    app a = {
        .paths = paths,
        .config_path = config_path,
        .startup = startup,
        .config_ms = config_ms,
        .os_ms = os_ms,
        .ports =
            {
                .clock = bs_host_clock(),
                .fs = bs_host_fs(),
                .http = bs_curl_http(),
                .artwork = artwork ? bs_artwork_port_of(artwork) : NULL,
            },
    };
    /* The ports are complete before the opener starts: the core keeps them. */
    if (os)
        bs_app_os_add_ports(os, font_dir, &a.ports);
    g_fake_player = !g_bench && !sync_once && bs_switch_on("BIGSCREEN_DEV_FAKE_PLAYER");
    if (g_bench) /* the return phase plays with a stand-in: no libmpv, no display switch (ticket 41) */
        bs_bench_player_install(&a.ports);
    else if (g_fake_player) /* dev: the same, with made-up tracks (ticket 39) */
        bs_bench_player_install_dev(&a.ports);
    a.setup_ms = bs_mono_ms() - t0 - os_ms;

    int rc = BS_EXIT_FAILED;
    if (sync_once) {
        /* --sync-once is headless: no background checks, no probes. */
        a.core = bs_core_open_for_startup(*startup, &a.ports, &paths->dirs, false);
        bs_cold_mark(BS_COLD_CORE);
        const char *why = NULL;
        if (a.core && sync_headless(a.core, artwork, &why)) {
            BS_LOG_I("app", "--sync-once: catalog and art synced, exiting");
            rc = BS_EXIT_OK;
        } else if (a.core) {
            BS_LOG_E("app", "--sync-once: the catalog sync failed: %s", why);
            printf("--sync-once: the catalog sync failed: %s\n", why);
        }
    } else {
        const bs_config_result *cr = (*startup)->config_result;
        a.shares = bs_shares_check_new(bs_host_fs(), bs_startup_check_shares, wake_startup);
        if (cr && cr->config && cr->config->path_map_count)
            bs_shares_check_start(a.shares, *startup);
        a.opening = pthread_create(&a.opener, NULL, opener_main, &a) == 0;
        if (!a.opening) {
            BS_LOG_W("app", "couldn't start a thread to open the core; opening it first");
            opener_main(&a);
            bs_cold_mark_at(BS_COLD_CHECKS, a.checks_ms);
            bs_cold_mark_at(BS_COLD_CORE, a.core_ms);
        }
        bs_app_window window = {
            .font_dir = font_dir,
            .cache_dir = paths->dirs.cache,
            .bench = g_bench,
            .windowed = cr && cr->config && !cr->config->ui.fullscreen,
            .relock_ms = cr && cr->config ? (double)bs_display_longest_relock_ms(&cr->config->playback) : 0,
            .artwork = artwork,
            .art_dir = art_dir,
            .art_store = art_store,
            .restart = app_restart,
            .restart_ctx = &a,
            .await_core = app_await_core,
            .poll_core = app_poll_core,
            .core_ctx = &a,
        };
        rc = bs_app_os_run_window(os, NULL, &window);
        app_await_core(&a); /* the window always waits for it; this is in case it never ran */
        /* The window's loop ended any session as it closed; this is in
         * case it didn't: before the display is put back and the art
         * workers go, never in bs_core_close (ticket 55). */
        bs_core_closing(a.core);
    }
    /* The window is gone and the Resume Point saved. Stop listening, put
     * the display back, let go of the lock and tell the Supervisor before the
     * teardown below (the Media Share's checks, artwork, core), which can
     * block in the kernel for minutes on a hung Media Share (ADR 0006's
     * amendment, ticket 28). libmpv's stop wait and teardown are not part of
     * it: they ran as the window closed, before this (bs_ui_run's end, the
     * window already hidden), and are bounded at about 2 s by leaving a
     * stuck mpv behind (mpv_stop.h). */
    if (os)
        bs_app_os_closing(os);
    /* The Media Share never answered while the window was open: wait for it
     * now (this can block on a hung share), for its lines. */
    if (a.shares) {
        bs_check_report r = {0};
        double took_ms = 0;
        if (bs_shares_check_finish(a.shares, &r, &took_ms))
            finish_shares(&a, &r, took_ms, false);
        bs_check_report_clear(&r);
        a.shares = NULL;
    }
    /* Stops the artwork workers, then the network thread (its callbacks
     * reach the pipeline), then the core they were feeding (the one Try
     * again may have replaced). */
    bs_artwork_destroy(artwork);
    bs_art_store_close(art_store); /* after the window's loaders and the workers */
    bs_core_close(a.core);
    bs_app_os_free(os);
    free(title_font);
    free(art_dir);
    free(font_dir);
    return rc;
}

int bs_cli_main(int argc, char **argv)
{
    cli_options opt;
    if (!parse_args(argc, argv, &opt)) {
        usage(stderr);
        return BS_EXIT_USAGE;
    }
    if (opt.help) {
        usage(stdout);
        return BS_EXIT_OK;
    }
    if (opt.version) {
        printf("bigscreen %s\n", BS_BUILD);
        return BS_EXIT_OK;
    }
    /* [keys] validation asks SDL's tables (no video needed), on this thread. */
    key_names.main_thread = pthread_self();
    bs_input_set_key_name_known(key_name_known);

    bs_cold_mark(BS_COLD_MAIN);
    g_bench = opt.bench;
    bs_log_file_sink sink = {0};
    bs_log_file_sink_install(&sink);

    bs_paths paths;
    if (!bs_host_paths(&paths)) {
        if (host_style() == BS_PATH_WINDOWS)
            BS_LOG_E("startup", "Windows didn't say where %%APPDATA%% and %%LOCALAPPDATA%% are, so bigscreen doesn't know where its files go.");
        else
            BS_LOG_E("startup", "HOME isn't set and neither are the XDG_*_HOME variables, so bigscreen doesn't know where its files go. Set HOME.");
        return BS_EXIT_FAILED;
    }
    /* --config and --share-root as the admin wrote them, in the core's form. */
    char *config_path = bs_path_internal(host_style(), opt.config_path ? opt.config_path : paths.config_file);
    char *share_root = opt.share_root ? bs_path_internal(host_style(), opt.share_root) : NULL;
    if (opt.keys) {
        /* Needs no config, no lock, no supervisor. */
        int rc = run_keys(config_path, paths.home);
        free(share_root);
        free(config_path);
        bs_paths_free(&paths);
        bs_log_set_sink(NULL, NULL);
        key_names_clear();
        return rc;
    }
    if (opt.display_modes) {
        /* Needs no config. */
        int rc = bs_cli_display_modes(&paths);
        free(share_root);
        free(config_path);
        bs_paths_free(&paths);
        bs_log_set_sink(NULL, NULL);
        key_names_clear();
        return rc;
    }

    /* A plain launch checks the config here and the folders with the core,
     * on its own thread (run_app); everything else runs every check now. */
    bool window = !opt.paths && !opt.check && !opt.sync_once;
    double t0 = bs_mono_ms();
    bs_startup *startup = window ? bs_startup_run_config(bs_host_fs(), &paths, config_path)
                                 : bs_startup_run_blocking(bs_host_fs(), &paths, config_path);
    double config_ms = bs_mono_ms() - t0;
    if (!window)
        bs_cold_mark(BS_COLD_CHECKS);
    open_log(&sink, &paths, startup);
    {
        char *shown = bs_paths_display(&paths, host_style(), config_path); /* host names in the Flatpak (ticket 25) */
        BS_LOG_I("startup", "bigscreen %s, config %s", BS_BUILD, shown);
        free(shown);
    }
    bs_switches_log(); /* which BIGSCREEN_* switches were set, and any this build doesn't read (XC-16) */

    int rc = opt.paths   ? run_paths(&paths, startup, config_path, share_root)
             : opt.check && opt.files ? run_check_files(startup)
             : opt.check ? run_check(startup)
                         : run_app(&paths, &startup, config_path, opt.sync_once, config_ms);

    bs_startup_free(startup);
    free(share_root);
    free(config_path);
    bs_paths_free(&paths);
    bs_curl_http_cleanup();
    bs_log_file_sink_close(&sink);
    bs_log_set_sink(NULL, NULL);
    key_names_clear();
    return rc;
}
