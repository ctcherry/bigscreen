/*
 * The CLI test seam: runs the real `bigscreen` binary as a subprocess with
 * HOME and the XDG_*_HOME variables pointing into a temp tree, and captures
 * stdout, stderr and the exit code. Meson passes the binary's path in
 * $BIGSCREEN_BIN.
 *
 *     cli_env *env = cli_env_new();
 *     cli_env_write_config(env, "...", 0600);
 *     cli_result r = cli_run(env, "--check", NULL);
 *     CHECK_INT(r.exit_code, 0);
 *     CHECK_CONTAINS(r.out, "...");
 *     cli_result_free(&r);
 *     cli_env_free(env);
 *
 * A fake Sonarr or Radarr (tests/cli/fake_source.py) can run beside it:
 *
 *     cli_source *sonarr = cli_source_start(env, "sonarr-key");
 *     cli_source_route(sonarr, "/api/v3/rootfolder", 200, "[...]");
 *     ... a config with url = cli_source_url(sonarr) ...
 *     char *log = cli_source_requests(sonarr);  // "GET /api/v3/... key=..."
 *
 * Sources stop when the env is freed.
 */
#ifndef BS_CLI_HARNESS_H
#define BS_CLI_HARNESS_H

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

/* Runs bigscreen with the NULL-terminated arguments. */
cli_result cli_run(cli_env *env, ...);
void cli_result_free(cli_result *result);

/* ---- Fake Catalog Source ------------------------------------------------ */

/* Starts a fake source that answers 401 unless X-Api-Key is `api_key`. */
cli_source *cli_source_start(cli_env *env, const char *api_key);
/* "http://127.0.0.1:<port>" */
const char *cli_source_url(const cli_source *source);
/* Answers GET `path` (with any query) with `status` and `body`. A later
 * route for the same path replaces an earlier one. */
void cli_source_route(cli_source *source, const char *path, int status, const char *body);
/* Every request so far, one "METHOD PATH key=<X-Api-Key or ->" per line. */
/* The same, with the body copied from a file (binary is fine: images). */
void cli_source_route_file(cli_source *source, const char *path, int status, const char *body_file);
char *cli_source_requests(const cli_source *source);
/* A URL where nothing listens, for "can't reach" tests. */
char *cli_unreachable_url(void);

#endif
