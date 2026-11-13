/*
 * The CLI test seam: runs the real `bigscreen` binary as a subprocess with
 * its folders pointing into a temp tree (HOME and XDG_*_HOME on POSIX;
 * USERPROFILE, APPDATA and LOCALAPPDATA on Windows), and captures stdout,
 * stderr and the exit code. Meson passes the binary's path in
 * $BIGSCREEN_BIN. The per-OS half is cli_harness_os.h.
 *
 *     cli_env *env = cli_env_new();
 *     cli_env_write_config(env, "...", 0600);
 *     cli_result r = cli_run(env, "--check", NULL);
 *     CHECK_INT(r.exit_code, 0);
 *     CHECK_CONTAINS(r.out, "...");
 *     cli_result_free(&r);
 *     cli_env_free(env);
 *
 * A fake Sonarr or Radarr (fake_source.c, a thread in the test) can run
 * beside it:
 *
 *     cli_source *sonarr = cli_source_start(env, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
 *     cli_source_route(sonarr, "/api/v3/rootfolder", 200, "[...]");
 *     ... a config with url = cli_source_url(sonarr) ...
 *     char *log = cli_source_requests(sonarr);  // "GET /api/v3/... key=..."
 *
 * Sources stop when the env is freed.
 */
#ifndef BS_CLI_HARNESS_H
#define BS_CLI_HARNESS_H

#include <stdbool.h>

#include "core/util.h" /* bs_xasprintf, bs_path_join for tests */

typedef struct cli_source cli_source;

typedef struct cli_env {
    char *root;
    char *home;        /* root/home */
    char *config_home; /* root/home/.config etc. */
    char *cache_home;
    char *data_home;
    char *state_home;
    char *config_path; /* config_home/bigscreen/config.toml */
    char *log_path;    /* state_home/bigscreen/bigscreen.log */
    char *cache_dir;   /* bigscreen's cache: cache_home/bigscreen on POSIX,
                        * localappdata/bigscreen/cache on Windows */
    /* How bigscreen shows its folders, for expected strings: "~/.config/
     * bigscreen/config.toml", "~/.cache/bigscreen", "~/.local/share/
     * bigscreen" and "~/.local/state/bigscreen" on POSIX; the whole
     * path (C:\...\AppData\...) on Windows. */
    char *shown_config;
    char *shown_cache;
    char *shown_data;
    char *shown_state;
    char *runtime_dir; /* root/run: XDG_RUNTIME_DIR, for the single-instance lock */
    char *appdata;     /* Windows only (else NULL): root/home/AppData/Roaming */
    char *localappdata; /* Windows only: root/home/AppData/Local */
    /* True: the child gets SDL_VIDEO_DRIVER=dummy, so a plain launch can't
     * open its window. On POSIX it starts false: the child has no
     * WAYLAND_DISPLAY or DISPLAY, so it has no display anyway. Windows
     * always has one, so there cli_env_new turns it on. */
    bool no_display;
    cli_source *sources[4];
    int source_count;
} cli_env;

typedef struct cli_result {
    int exit_code; /* -1 if killed by a signal */
    char *out;
    char *err;
} cli_result;

cli_env *cli_env_new(void);
void cli_env_free(cli_env *env);

/* Writes root/<relpath>, creating parent dirs; returns the absolute path
 * (free it). */
char *cli_env_write(cli_env *env, const char *relpath, const char *contents, unsigned mode);
void cli_env_write_config(cli_env *env, const char *toml, unsigned mode);
/* Makes root/<relpath>; returns the absolute path (free it). */
char *cli_env_mkdir(cli_env *env, const char *relpath);
/* Reads a whole file, or NULL. */
char *cli_read_file(const char *path);
/* `path` as bigscreen shows it (core's bs_path_display), for expected
 * strings: the identity on POSIX, '\' separators on Windows. Free it. */
char *cli_display_path(const char *path);
/* How this OS spells paths, for bs_path_join and friends in tests. */
bs_path_style cli_path_style(void);

/* Runs bigscreen with the NULL-terminated arguments. */
cli_result cli_run(cli_env *env, ...);
void cli_result_free(cli_result *result);

/* ---- Background processes ------------------------------------------------
 *
 * A process started with the env's variables (as cli_run) plus extra_env
 * ("NAME=value", NULL-terminated, or NULL; "NAME=-" removes one), stdin
 * from the null device and its output in files. Signals by number are in
 * cli_harness_posix.h. */
typedef struct cli_proc cli_proc;

/* bin NULL: bigscreen. The arguments end with NULL. */
cli_proc *cli_spawn(cli_env *env, const char *bin, const char *const *extra_env, ...);
/* Where its stderr and stdout go, for cli_wait_for. */
const char *cli_proc_err_path(const cli_proc *p);
const char *cli_proc_out_path(const cli_proc *p);
/* Asks it to close (SIGTERM; WM_CLOSE on Windows). */
void cli_proc_close(cli_proc *p);
/* Ends it at once (SIGKILL; TerminateProcess on Windows). */
void cli_proc_terminate(cli_proc *p);
/* Waits for it to exit; frees p. */
cli_result cli_proc_wait(cli_proc *p);
/* Polls `path` until it contains `needle`; false after timeout_ms. */
bool cli_wait_for(const char *path, const char *needle, int timeout_ms);

/* ---- Fake Catalog Source ------------------------------------------------ */

/* Starts a fake source that answers 401 unless X-Api-Key is `api_key`. */
cli_source *cli_source_start(cli_env *env, const char *api_key);
/* "http://127.0.0.1:<port>" */
const char *cli_source_url(const cli_source *source);
/* Answers GET `path` (with any query) with `status` and `body`. A later
 * route for the same path replaces an earlier one. */
void cli_source_route(cli_source *source, const char *path, int status, const char *body);
/* The same, with the body copied from a file (binary is fine: images). */
void cli_source_route_file(cli_source *source, const char *path, int status, const char *body_file);
/* Sleeps `ms` before answering each request from now on (0: none). The
 * source serves one connection at a time, so N requests take N * ms. */
void cli_source_set_delay_ms(cli_source *source, int ms);
/* Every request so far, one "METHOD PATH key=<X-Api-Key or ->" per line. */
char *cli_source_requests(const cli_source *source);
/* A URL where nothing listens, for "can't reach" tests. */
char *cli_unreachable_url(void);

#endif
