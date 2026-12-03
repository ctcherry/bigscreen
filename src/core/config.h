/*
 * Config: parses and validates config.toml into a fully defaulted,
 * immutable value, or a list of errors. Warnings (unknown keys, readable
 * permissions) never stop a value being returned.
 *
 * Adding a config key: add the field here, its default and validation in
 * config.c (the per-section key tables), a commented line in
 * config_template.c, and a test in tests/core/test_config.c.
 */
#ifndef BS_CONFIG_H
#define BS_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/diag.h"
#include "core/log.h"
#include "core/ports.h"
#include "core/rgb.h"

typedef struct bs_source_config {
    char *url;          /* http(s)://host:port, without a trailing slash */
    char *api_key;      /* resolved: read from api_key_file when given */
    char *api_key_file; /* NULL when the key was inline */
} bs_source_config;

typedef enum bs_source_scope {
    BS_SOURCE_BOTH,
    BS_SOURCE_SONARR,
    BS_SOURCE_RADARR,
} bs_source_scope;

typedef struct bs_path_rule {
    char *from;
    char *to;
    bs_source_scope source;
    int line;
} bs_path_rule;

typedef struct bs_key_binding {
    char *action;
    char **keys;
    size_t key_count;
    int line;
} bs_key_binding;

/* A list of strings, such as language codes. */
typedef struct bs_string_list {
    char **items;
    size_t count;
} bs_string_list;

typedef struct bs_playback_config {
    bool auto_play;
    int still_watching_after;   /* Auto-played Episodes before asking; 0 = never */
    int64_t credits_fallback_ms;
    bs_string_list audio_languages;
    bs_string_list subtitle_languages;
    bool refresh_rate_switching;
    int64_t relock_delay_film_ms;  /* into 23.976/24/25 */
    int64_t relock_delay_60_ms;    /* back to 60/59.94 */
    int64_t relock_delay_59_60_ms; /* between 59.94 and 60 */
    int64_t relock_delay_hdr_ms;   /* when the Display's HDR changes too (ticket 03) */
    int cache_mb;                  /* mpv's read-ahead cache, MiB; 0 = mpv's own (cache=auto) */
    bool hdr_output; /* HDR films go out as HDR10 where the desktop is in HDR (.scratch/hdr-output) */
    bool hdr_switching; /* turn the Display's HDR on for an HDR film, and back (ticket 03) */
} bs_playback_config;

/* [ui] (Windows tickets 33 and 34). */
typedef struct bs_ui_config {
    bs_rgb accent; /* focus, progress and the primary action; BS_ACCENT_DEFAULT = amber */
    bool fullscreen; /* start fullscreen (else a normal window); F toggles */
} bs_ui_config;

typedef struct bs_config {
    char *path;
    bs_source_config sonarr;
    bs_source_config radarr;
    double watched_threshold; /* percent, 50-100 */
    int64_t missing_grace_ms;
    int64_t quick_check_interval_ms;
    int64_t full_sweep_interval_ms;
    bs_log_level log_level;
    bs_playback_config playback;
    bs_ui_config ui;
    bs_player_option *mpv; /* [mpv] overrides, in file order */
    size_t mpv_count;
    bs_path_rule *path_map;
    size_t path_map_count;
    bs_key_binding *keys; /* parsed only; validated by the Input Mapper */
    size_t key_count;
} bs_config;

typedef struct bs_config_result {
    const bs_config *config; /* NULL when there is any error */
    bs_diags diags;
} bs_config_result;

/* Reads and validates the file through the fs port, whose path_style
 * decides which paths are absolute (drive letters and UNC under windows).
 * `home` (may be NULL) expands a leading "~/" in api_key_file. Also warns when the file, or an
 * api_key_file, is readable by others (bs_fs_stat.others_can_read), with the fix for the path
 * style: chmod 600, or icacls granting `account` (DOMAIN\user; may be NULL) alone. `flatpak`
 * says the app is sandboxed, where only the config folder is visible (ADR 0006): a missing
 * api_key_file outside it gets that hint. Never returns NULL. */
bs_config_result *bs_config_load(const bs_fs_port *fs, const char *home, const char *account, const char *path,
                                 bool flatpak);
void bs_config_result_free(bs_config_result *result);

/* `s` as a TOML basic string, quotes included: '"' and '\' escaped, a
 * newline and a tab as \n and \t, other control characters as \uXXXX.
 * Free it. For the config lines `bigscreen paths` and `bigscreen keys`
 * print. */
char *bs_toml_basic_string(const char *s);

/* The fully commented first-launch template, its prose (folders, chmod,
 * examples) in the path style's terms. */
const char *bs_config_template(bs_path_style style);
/* Writes the template (mode 0600, parent dirs 0700). 0 or errno. */
int bs_config_write_template(const bs_fs_port *fs, const char *path);

#endif
