#include "core/config.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <tomlc17.h>

#include "core/duration.h"
#include "core/fs_errors.h"
#include "core/path_map.h"

/* ---- Defaults --------------------------------------------------------------- */

#define DEFAULT_WATCHED_THRESHOLD 90.0
#define DEFAULT_MISSING_GRACE_MS (3LL * 24 * 3600 * 1000)
#define DEFAULT_QUICK_CHECK_MS (15LL * 60 * 1000)
#define DEFAULT_FULL_SWEEP_MS (24LL * 3600 * 1000)
#define DEFAULT_LOG_LEVEL BS_LOG_INFO
#define DEFAULT_AUTO_PLAY true
#define DEFAULT_STILL_WATCHING_AFTER 3
#define DEFAULT_CREDITS_FALLBACK_MS 15000 /* ticket 48: Auto-play at the end of the file, never before */
#define DEFAULT_SUBTITLE_LANGUAGE "en"
#define DEFAULT_REFRESH_RATE_SWITCHING true
#define DEFAULT_HDR_OUTPUT true
#define DEFAULT_HDR_SWITCHING false /* until tried on the TV (ticket 03) */
#define DEFAULT_RELOCK_FILM_MS 5500
#define DEFAULT_RELOCK_60_MS 4500
#define DEFAULT_RELOCK_59_60_MS 4000
#define DEFAULT_RELOCK_HDR_MS 8000
#define DEFAULT_CACHE_MB 500
#define DEFAULT_FULLSCREEN true

#define MINUTE_MS (60LL * 1000)
#define HOUR_MS (60 * MINUTE_MS)
#define DAY_MS (24 * HOUR_MS)

/* ---- Parse context ------------------------------------------------------------ */

typedef struct parser {
    const bs_fs_port *fs;
    const char *home;
    const char *account;
    const char *path;
    char *config_dir;
    bool flatpak; /* sandboxed: only the config folder is visible (ADR 0006) */
    bs_config *config;
    bs_diags *diags;
} parser;

#define ERR(p, key, d, ...) bs_diags_add((p)->diags, BS_ERROR, (key), (d).lineno, __VA_ARGS__)
#define WARN(p, key, d, ...) bs_diags_add((p)->diags, BS_WARNING, (key), (d).lineno, __VA_ARGS__)

/* ---- Typed keys, table-driven -------------------------------------------------- */

typedef enum key_kind {
    KEY_PERCENT,
    KEY_DURATION,
    KEY_LOG_LEVEL,
    KEY_BOOL,
    KEY_INT,
    KEY_LANGUAGES,
    KEY_COLOR, /* a bad one warns and keeps the default: it only changes how things look */
} key_kind;

typedef struct key_spec {
    const char *name;
    key_kind kind;
    size_t offset;    /* into bs_config */
    int64_t min, max; /* durations in ms, ints, percents */
    const char *example;
    const char *range_fix; /* overrides the generic "Set it to ..." */
} key_spec;

#define AT(field) offsetof(bs_config, field)

static const key_spec top_keys[] = {
    {"watched_threshold", KEY_PERCENT, AT(watched_threshold), 50, 100, "90", "Set it to a percentage such as 90."},
    {"missing_grace", KEY_DURATION, AT(missing_grace_ms), 0, 365 * DAY_MS, "3d", NULL},
    {"quick_check_interval", KEY_DURATION, AT(quick_check_interval_ms), MINUTE_MS, DAY_MS, "15m", NULL},
    {"full_sweep_interval", KEY_DURATION, AT(full_sweep_interval_ms), HOUR_MS, 30 * DAY_MS, "24h", NULL},
    {"log_level", KEY_LOG_LEVEL, AT(log_level), 0, 0, NULL, NULL},
};

static const key_spec playback_keys[] = {
    {"auto_play", KEY_BOOL, AT(playback.auto_play), 0, 0, NULL, NULL},
    {"still_watching_after", KEY_INT, AT(playback.still_watching_after), 0, 50, "3", "Set it to 3, or 0 to never ask."},
    {"credits_fallback", KEY_DURATION, AT(playback.credits_fallback_ms), 0, 10 * MINUTE_MS, "15s", NULL},
    {"audio_languages", KEY_LANGUAGES, AT(playback.audio_languages), 0, 0, NULL, NULL},
    {"subtitle_languages", KEY_LANGUAGES, AT(playback.subtitle_languages), 0, 0, NULL, NULL},
    {"refresh_rate_switching", KEY_BOOL, AT(playback.refresh_rate_switching), 0, 0, NULL, NULL},
    {"relock_delay_film", KEY_DURATION, AT(playback.relock_delay_film_ms), 0, 30000, "5.5s", NULL},
    {"relock_delay_60", KEY_DURATION, AT(playback.relock_delay_60_ms), 0, 30000, "4.5s", NULL},
    {"relock_delay_59_60", KEY_DURATION, AT(playback.relock_delay_59_60_ms), 0, 30000, "4s", NULL},
    {"relock_delay_hdr", KEY_DURATION, AT(playback.relock_delay_hdr_ms), 0, 30000, "8s", NULL},
    {"cache_mb", KEY_INT, AT(playback.cache_mb), 0, 4096, "500",
     "Set it to 500, or 0 to leave the cache to mpv (cache=auto)."},
    {"hdr_output", KEY_BOOL, AT(playback.hdr_output), 0, 0, NULL, NULL},
    {"hdr_switching", KEY_BOOL, AT(playback.hdr_switching), 0, 0, NULL, NULL},
};

static const key_spec ui_keys[] = {
    {"fullscreen", KEY_BOOL, AT(ui.fullscreen), 0, 0, NULL, NULL},
    {"accent", KEY_COLOR, AT(ui.accent), 0, 0, NULL, NULL},
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const key_spec *find_spec(const key_spec *specs, size_t n, const char *name)
{
    for (size_t i = 0; i < n; i++)
        if (strcmp(specs[i].name, name) == 0)
            return &specs[i];
    return NULL;
}

static void free_strings(char **items, size_t count)
{
    for (size_t i = 0; i < count; i++)
        free(items[i]);
    free(items);
}

/* Parses a list of non-empty strings; false if it isn't one. */
static bool string_list(toml_datum_t d, char ***out, size_t *out_count)
{
    if (d.type != TOML_ARRAY)
        return false;
    for (int i = 0; i < d.u.arr.size; i++)
        if (d.u.arr.elem[i].type != TOML_STRING || d.u.arr.elem[i].u.str.len == 0)
            return false;
    char **items = bs_xcalloc((size_t)d.u.arr.size, sizeof *items);
    for (int i = 0; i < d.u.arr.size; i++)
        items[i] = bs_xstrdup(d.u.arr.elem[i].u.s);
    *out = items;
    *out_count = (size_t)d.u.arr.size;
    return true;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* "#RRGGBB" or "RRGGBB"; false if it isn't one. */
static bool parse_hex_color(const char *s, bs_rgb *out)
{
    if (*s == '#')
        s++;
    if (strlen(s) != 6)
        return false;
    int v[3];
    for (int i = 0; i < 3; i++) {
        int hi = hex_digit(s[2 * i]), lo = hex_digit(s[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        v[i] = hi * 16 + lo;
    }
    *out = bs_rgb_from_bytes(v[0], v[1], v[2]);
    return true;
}

/* A colour key: "#RRGGBB", "RRGGBB" or [r, g, b] (0-255). A bad value
 * warns, naming the key, and the default stays. */
static void apply_color(parser *p, const char *key, toml_datum_t d, bs_rgb *out)
{
    if (d.type == TOML_STRING) {
        if (!parse_hex_color(d.u.s, out))
            WARN(p, key, d,
                 "%s \"%s\" isn't a colour. Write it as \"#RRGGBB\", such as \"#FFBD5C\". "
                 "Using the default amber.",
                 key, d.u.s);
        return;
    }
    if (d.type == TOML_ARRAY) {
        bool three = d.u.arr.size == 3;
        for (int i = 0; three && i < 3; i++)
            three = d.u.arr.elem[i].type == TOML_INT64;
        if (!three) {
            WARN(p, key, d,
                 "%s must list three whole numbers, red, green and blue, such as [255, 189, 92]. "
                 "Using the default amber.",
                 key);
            return;
        }
        int64_t v[3];
        for (int i = 0; i < 3; i++)
            v[i] = d.u.arr.elem[i].u.int64;
        for (int i = 0; i < 3; i++) {
            if (v[i] < 0 || v[i] > 255) {
                WARN(p, key, d,
                     "%s [%lld, %lld, %lld] has a value outside 0-255. Each of red, green and blue is 0 to 255, "
                     "such as [255, 189, 92]. Using the default amber.",
                     key, (long long)v[0], (long long)v[1], (long long)v[2]);
                return;
            }
        }
        *out = bs_rgb_from_bytes((int)v[0], (int)v[1], (int)v[2]);
        return;
    }
    WARN(p, key, d,
         "%s must be a colour, \"#RRGGBB\" in quotes or [red, green, blue], such as \"#FFBD5C\" or "
         "[255, 189, 92]. Using the default amber.",
         key);
}

static void apply_typed_key(parser *p, const key_spec *spec, const char *key, toml_datum_t d)
{
    char *base = (char *)p->config + spec->offset;
    char lo[32], hi[32];
    switch (spec->kind) {
    case KEY_PERCENT: {
        double v;
        if (d.type == TOML_INT64)
            v = (double)d.u.int64;
        else if (d.type == TOML_FP64)
            v = d.u.fp64;
        else {
            ERR(p, key, d, "%s must be a number, such as %s.", key, spec->example);
            return;
        }
        if (!(v >= (double)spec->min && v <= (double)spec->max)) { /* false for NaN too */
            ERR(p, key, d, "%s is %g but must be between %lld and %lld. %s", key, v,
                (long long)spec->min, (long long)spec->max, spec->range_fix);
            return;
        }
        *(double *)base = v;
        return;
    }
    case KEY_DURATION: {
        if (d.type != TOML_STRING) {
            ERR(p, key, d, "%s must be a duration in quotes with a unit, such as \"%s\".", key, spec->example);
            return;
        }
        int64_t ms;
        if (!bs_duration_parse(d.u.s, &ms)) {
            ERR(p, key, d, "%s \"%s\" isn't a duration. Write it with a unit, such as \"%s\".", key, d.u.s,
                spec->example);
            return;
        }
        if (ms < spec->min || ms > spec->max) {
            bs_duration_format(spec->min, lo, sizeof lo);
            bs_duration_format(spec->max, hi, sizeof hi);
            ERR(p, key, d, "%s is \"%s\" but must be between %s and %s. Set it to a duration such as \"%s\".",
                key, d.u.s, lo, hi, spec->example);
            return;
        }
        *(int64_t *)base = ms;
        return;
    }
    case KEY_LOG_LEVEL: {
        if (d.type != TOML_STRING) {
            ERR(p, key, d, "%s must be one of \"error\", \"warn\", \"info\" or \"debug\".", key);
            return;
        }
        if (!bs_log_level_parse(d.u.s, (bs_log_level *)base))
            ERR(p, key, d, "%s \"%s\" isn't a log level. Use \"error\", \"warn\", \"info\" or \"debug\".", key, d.u.s);
        return;
    }
    case KEY_BOOL:
        if (d.type != TOML_BOOLEAN) {
            ERR(p, key, d, "%s must be true or false.", key);
            return;
        }
        *(bool *)base = d.u.boolean;
        return;
    case KEY_INT:
        if (d.type != TOML_INT64) {
            ERR(p, key, d, "%s must be a whole number, such as %s.", key, spec->example);
            return;
        }
        if (d.u.int64 < spec->min || d.u.int64 > spec->max) {
            ERR(p, key, d, "%s is %lld but must be between %lld and %lld. %s", key, (long long)d.u.int64,
                (long long)spec->min, (long long)spec->max, spec->range_fix);
            return;
        }
        *(int *)base = (int)d.u.int64;
        return;
    case KEY_LANGUAGES: {
        char **items;
        size_t count;
        if (!string_list(d, &items, &count)) {
            ERR(p, key, d, "%s must be a list of language codes, such as [\"en\"].", key);
            return;
        }
        bs_string_list *list = (bs_string_list *)base;
        free_strings(list->items, list->count);
        *list = (bs_string_list){.items = items, .count = count};
        return;
    }
    case KEY_COLOR:
        apply_color(p, key, d, (bs_rgb *)base);
        return;
    }
}

/* TOML puts every key after [mpv] or [keys] into that section: an easy slip. */
static void top_level_in_section(parser *p, const char *section, const char *name, toml_datum_t d)
{
    char *key = bs_xasprintf("%s.%s", section, name);
    WARN(p, key, d, "%s is ignored: %s is a top-level setting, so move it above the first [section].", key, name);
    free(key);
}

static void unknown_key(parser *p, const char *section, const char *name, toml_datum_t d)
{
    char *key = section ? bs_xasprintf("%s.%s", section, name) : bs_xstrdup(name);
    if (section && find_spec(top_keys, COUNT(top_keys), name))
        /* TOML puts every key after [radarr] into [radarr]: an easy slip. */
        WARN(p, key, d, "%s is ignored: %s is a top-level setting, so move it above the first [section].", key,
             name);
    else if (d.type == TOML_TABLE && !section && strcmp(name, "log") == 0)
        /* There is no [log]: the level is the top-level log_level (ticket 58). */
        WARN(p, key, d, "Unknown section [log] is ignored. Write log_level = \"debug\" (or \"info\", \"warn\", "
                        "\"error\") as a top-level setting, above the first [section].");
    else if (d.type == TOML_TABLE && !section)
        WARN(p, key, d, "Unknown section [%s] is ignored. Check its spelling against the template.", key);
    else
        WARN(p, key, d, "Unknown key %s is ignored. Check its spelling against the template.", key);
    free(key);
}

/* Parses a table of typed keys; unknown keys warn. */
static void parse_typed_table(parser *p, const char *section, const key_spec *specs, size_t n,
                              toml_datum_t table)
{
    for (int i = 0; i < table.u.tab.size; i++) {
        const char *name = table.u.tab.key[i];
        toml_datum_t value = table.u.tab.value[i];
        const key_spec *spec = find_spec(specs, n, name);
        if (!spec) {
            unknown_key(p, section, name, value);
            continue;
        }
        char *key = section ? bs_xasprintf("%s.%s", section, name) : bs_xstrdup(name);
        apply_typed_key(p, spec, key, value);
        free(key);
    }
}

/* ---- [sonarr] / [radarr] ----------------------------------------------------- */

typedef struct source_info {
    const char *section; /* "sonarr" */
    const char *display; /* "Sonarr" */
    int port;
} source_info;

static const source_info SONARR = {"sonarr", "Sonarr", 8989};
static const source_info RADARR = {"radarr", "Radarr", 7878};

static char *trim(const char *s)
{
    while (*s && isspace((unsigned char)*s))
        s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1]))
        n--;
    return bs_xstrndup(s, n);
}

/* A value that looks like a bare API key (a long token of letters and digits
 * with no path or address punctuation), so a message can say so instead of
 * echoing it. */
static bool looks_like_key(const char *s)
{
    size_t n = strlen(s);
    if (n < 20)
        return false;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s))
            return false;
    return true;
}

static bool is_hex_key(const char *s)
{
    if (strlen(s) != 32)
        return false;
    for (; *s; s++)
        if (!isxdigit((unsigned char)*s))
            return false;
    return true;
}

/* Checks the text of an API key, in `data` of `len` bytes (a key file's
 * content or an inline api_key). Returns the trimmed key, or NULL after an
 * error at `key`. `where` names the value ("sonarr.api_key_file \"...\""). The
 * key itself is never put in a message. */
static char *checked_key(parser *p, const char *key, toml_datum_t d, const char *where, const char *display,
                         const char *data, size_t len)
{
    if (len >= 3 && memcmp(data, "\xEF\xBB\xBF", 3) == 0) {
        data += 3;
        len -= 3;
    } else if (len >= 2 && (memcmp(data, "\xFF\xFE", 2) == 0 || memcmp(data, "\xFE\xFF", 2) == 0)) {
        ERR(p, key, d, "%s holds UTF-16 text, not a plain key. Save it as plain text (UTF-8) with only the %s API key in it.",
            where, display);
        return NULL;
    }
    if (memchr(data, '\0', len)) {
        ERR(p, key, d, "%s has a NUL byte in it, so it isn't plain text (UTF-16?). Save it as plain text (UTF-8) with only the %s API key in it.",
            where, display);
        return NULL;
    }
    char *value = trim(data);
    if (!*value) {
        ERR(p, key, d, "%s is empty. Put the %s API key in it.", where, display);
        free(value);
        return NULL;
    }
    for (const char *q = value; *q; q++)
        if (isspace((unsigned char)*q) || iscntrl((unsigned char)*q)) {
            ERR(p, key, d, "%s holds spaces, line breaks or control characters, which an API key never has. Put only the %s API key in it, on one line.",
                where, display);
            free(value);
            return NULL;
        }
    if (!is_hex_key(value))
        WARN(p, key, d, "%s isn't 32 hexadecimal characters, which %s's API keys are. Check that you copied the whole key from Settings > General.",
             where, display);
    return value;
}

/* Under the windows style, a path with a root that isn't a full one: "\foo"
 * (no drive), "C:foo" (relative to that drive's current folder) or
 * "\\server" (no share). Says why, for "<key> \"<path>\" ...", or NULL when
 * the path is fine. `path` is in the core's form. */
static char *partial_root_problem(bs_path_style style, const char *path)
{
    size_t root = bs_path_root_len(style, path);
    if (!root || bs_path_is_absolute(style, path))
        return NULL;
    char *shown = bs_path_display(style, path + root);
    char *why;
    if (root == 2 && path[1] == ':')
        why = bs_xasprintf("has a drive letter but no \\ after it. Write it in full, such as \"%c:\\%s\".",
                           path[0], shown);
    else if (root == 1)
        why = bs_xasprintf("starts with \\ but has no drive letter. Write it in full, such as \"C:\\%s\".", shown);
    else
        why = bs_xstrdup("names a server but no share. Write it as \"\\\\server\\share\\folder\".");
    free(shown);
    return why;
}

/* A config path in the core's form: "~/" (and "~\" under windows) is under
 * home, an absolute path stays, anything else is next to the config file.
 * NULL, after an error at `key`, for a path with only part of a root. */
static char *resolve_path(parser *p, const char *key, toml_datum_t d)
{
    bs_path_style style = p->fs->path_style;
    char *path = bs_path_internal(style, d.u.s);
    char *out = NULL;
    char *why = partial_root_problem(style, path);
    if (why) {
        char *shown = bs_path_display(style, path);
        ERR(p, key, d, "%s \"%s\" %s", key, shown, why);
        free(shown);
        free(why);
    } else if (bs_path_is_absolute(style, path)) {
        out = bs_xstrdup(path);
    } else if (path[0] == '~' && path[1] == '/' && !(p->home && *p->home)) {
        ERR(p, key, d, "%s \"%s\" starts with ~ but bigscreen doesn't know your home folder. Write the full path.",
            key, d.u.s);
    } else if (path[0] == '~' && path[1] == '/') {
        out = bs_path_join(style, p->home, path + 2);
    } else {
        out = bs_path_join(style, p->config_dir, path);
    }
    free(path);
    return out;
}

/* The command that makes a file private, by path style: chmod on POSIX
 * (quoted or not, as each message has always shown it), icacls on Windows
 * with the account, so it works pasted as-is in cmd or PowerShell. With no
 * account known, cmd's own variables stand in for it. */
static char *private_command(bs_path_style style, const char *shown, const char *account, bool quoted)
{
    if (style == BS_PATH_WINDOWS)
        return bs_xasprintf("icacls \"%s\" /inheritance:r /grant:r \"%s:F\"", shown,
                            account && *account ? account : "%USERDOMAIN%\\%USERNAME%");
    return bs_xasprintf(quoted ? "chmod 600 \"%s\"" : "chmod 600 %s", shown);
}

/* `path` names something inside `folder` (both in the core's '/' form), with
 * no ".." step that could lead back out. */
static bool inside_folder(const char *path, const char *folder)
{
    size_t n = strlen(folder);
    if (strncmp(path, folder, n) != 0 || path[n] != '/')
        return false;
    for (const char *q = path + n; (q = strstr(q, "/..")) != NULL; q += 3)
        if (q[3] == '/' || q[3] == '\0')
            return false;
    return true;
}

static void read_key_file(parser *p, const source_info *src, bs_source_config *out, toml_datum_t d)
{
    char *key = bs_xasprintf("%s.api_key_file", src->section);
    if (looks_like_key(d.u.s)) {
        ERR(p, key, d, "%s looks like an API key, not the path of a file holding it. Put the key in a file and give that file's path, or write api_key = \"<key>\" instead.",
            key);
        free(key);
        return;
    }
    char *path = resolve_path(p, key, d);
    if (!path) {
        free(key);
        return;
    }
    out->api_key_file = path;
    char *shown = bs_path_display(p->fs->path_style, path);
    bs_fs_stat st;
    char *data = NULL;
    size_t len = 0;
    int err = p->fs->stat(p->fs->self, path, &st);
    if (!err)
        err = p->fs->read_file(p->fs->self, path, &data, &len);
    if (err && p->flatpak && bs_fs_why_kind_of(p->fs, path, err) == BS_FS_WHY_MISSING &&
        !inside_folder(path, p->config_dir)) {
        /* The sandbox's config folder is the host's ~/.config/bigscreen
         * bind-mounted, and nothing else of the home folder (ADR 0006). */
        ERR(p, key, d, "%s \"%s\" can't be read (%s). The Flatpak sees only files inside ~/.config/bigscreen, so move the file there and set %s to its name.",
            key, shown, bs_fs_strerror(err), key);
    } else if (err) {
        ERR(p, key, d, "%s \"%s\" can't be read (%s). Check the path and its permissions.", key, shown,
            bs_fs_strerror(err));
    } else {
        char *where = bs_xasprintf("%s \"%s\"", key, shown);
        out->api_key = checked_key(p, key, d, where, src->display, data, len);
        free(where);
        if (st.others_can_read) {
            char *fix = private_command(p->fs->path_style, shown, p->account, true);
            WARN(p, key, d, "%s \"%s\" is readable by other users. Run %s.", key, shown, fix);
            free(fix);
        }
    }
    free(shown);
    free(data);
    free(key);
}

static bool url_has_bad_character(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++)
        if (isspace((unsigned char)s[i]) || iscntrl((unsigned char)s[i]))
            return true;
    return false;
}

/* A non-empty host after the scheme and any userinfo. */
static bool url_has_host(const char *url)
{
    const char *auth = strstr(url, "://") + 3;
    const char *end = auth + strcspn(auth, "/");
    const char *at = NULL;
    for (const char *q = auth; q < end; q++)
        if (*q == '@')
            at = q;
    const char *host = at ? at + 1 : auth;
    return host < end && *host != ':';
}

static void parse_source(parser *p, const source_info *src, toml_datum_t table, bs_source_config *out)
{
    toml_datum_t url = {0}, api_key = {0}, api_key_file = {0};
    int line = table.lineno;
    for (int i = 0; i < table.u.tab.size; i++) {
        const char *name = table.u.tab.key[i];
        toml_datum_t value = table.u.tab.value[i];
        if (strcmp(name, "url") == 0)
            url = value;
        else if (strcmp(name, "api_key") == 0)
            api_key = value;
        else if (strcmp(name, "api_key_file") == 0)
            api_key_file = value;
        else
            unknown_key(p, src->section, name, value);
    }

    char *key = bs_xasprintf("%s.url", src->section);
    if (url.type == TOML_UNKNOWN || (url.type == TOML_STRING && url.u.str.len == 0)) {
        bs_diags_add(p->diags, BS_ERROR, key, url.lineno ? url.lineno : line,
                     "%s is missing. Add url = \"http://<host>:%d\" under [%s].", key, src->port, src->section);
    } else if (url.type != TOML_STRING) {
        ERR(p, key, url, "%s must be an address in quotes, such as \"http://nas:%d\".", key, src->port);
    } else if (looks_like_key(url.u.s)) {
        ERR(p, key, url, "%s looks like an API key, not an address. Set it to your %s address, such as \"http://nas:%d\"; the key goes in api_key or api_key_file.",
            key, src->display, src->port);
    } else if (strncmp(url.u.s, "http://", 7) != 0 && strncmp(url.u.s, "https://", 8) != 0) {
        char *shown = bs_url_display(url.u.s);
        ERR(p, key, url, "%s \"%s\" must start with http:// or https://. Set it to your %s address, such as \"http://nas:%d\".",
            key, shown, src->display, src->port);
        free(shown);
    } else if (url_has_bad_character(url.u.s, url.u.str.len)) {
        ERR(p, key, url, "%s has spaces or control characters in it. Set it to your %s address, such as \"http://nas:%d\".",
            key, src->display, src->port);
    } else if (strpbrk(url.u.s, "?#")) {
        ERR(p, key, url, "%s must be just the address, with no ? query or # fragment. Set it to your %s address, such as \"http://nas:%d\".",
            key, src->display, src->port);
    } else if (!url_has_host(url.u.s)) {
        ERR(p, key, url, "%s has no host name after http://. Set it to your %s address, such as \"http://nas:%d\".",
            key, src->display, src->port);
    } else {
        size_t n = (size_t)url.u.str.len;
        while (n > 0 && url.u.s[n - 1] == '/')
            n--;
        out->url = bs_xstrndup(url.u.s, n);
    }
    free(key);

    bool has_key = api_key.type != TOML_UNKNOWN && !(api_key.type == TOML_STRING && api_key.u.str.len == 0);
    bool has_file = api_key_file.type != TOML_UNKNOWN;
    char *key_key = bs_xasprintf("%s.api_key", src->section);
    char *file_key = bs_xasprintf("%s.api_key_file", src->section);
    if (has_key && has_file) {
        ERR(p, file_key, api_key_file, "%s and %s are both set. Keep only one of them.", key_key, file_key);
    } else if (has_file) {
        if (api_key_file.type != TOML_STRING || api_key_file.u.str.len == 0)
            ERR(p, file_key, api_key_file, "%s must be the path of a file holding the %s API key, in quotes.",
                file_key, src->display);
        else
            read_key_file(p, src, out, api_key_file);
    } else if (has_key) {
        if (api_key.type != TOML_STRING)
            ERR(p, key_key, api_key, "%s must be the %s API key in quotes.", key_key, src->display);
        else
            out->api_key = checked_key(p, key_key, api_key, key_key, src->display, api_key.u.s,
                                       (size_t)api_key.u.str.len);
    } else {
        bs_diags_add(p->diags, BS_ERROR, key_key, line,
                     "%s is missing. Add api_key = \"<key>\", or api_key_file = \"<file holding the key>\", "
                     "under [%s]; %s shows the key in Settings > General.",
                     key_key, src->section, src->display);
    }
    free(key_key);
    free(file_key);
}

/* ---- [mpv] ------------------------------------------------------------------ */

/* The shortest decimal text that reads back as exactly `v`; an integral value
 * is written without an exponent ("1500000000", not "1.5e+09"). */
static char *format_float(double v)
{
    if (isfinite(v) && v == floor(v) && fabs(v) < 1e15)
        return bs_xasprintf("%.0f", v);
    for (int digits = 15; digits < 17; digits++) {
        char *text = bs_xasprintf("%.*g", digits, v);
        if (strtod(text, NULL) == v)
            return text;
        free(text);
    }
    return bs_xasprintf("%.17g", v);
}

static void parse_mpv(parser *p, toml_datum_t table)
{
    bs_config *c = p->config;
    c->mpv = bs_xcalloc((size_t)table.u.tab.size, sizeof *c->mpv);
    for (int i = 0; i < table.u.tab.size; i++) {
        const char *name = table.u.tab.key[i];
        toml_datum_t v = table.u.tab.value[i];
        char *value;
        if (find_spec(top_keys, COUNT(top_keys), name)) {
            top_level_in_section(p, "mpv", name, v);
            continue;
        }
        switch (v.type) {
        case TOML_STRING: value = bs_xstrdup(v.u.s); break;
        case TOML_INT64: value = bs_xasprintf("%lld", (long long)v.u.int64); break;
        case TOML_FP64: value = format_float(v.u.fp64); break;
        case TOML_BOOLEAN: value = bs_xstrdup(v.u.boolean ? "yes" : "no"); break;
        default: {
            char *key = bs_xasprintf("mpv.%s", name);
            ERR(p, key, v, "%s must be a string, a number or true/false, such as vf = \"format:dolbyvision=no\".", key);
            free(key);
            continue;
        }
        }
        c->mpv[c->mpv_count++] = (bs_player_option){.name = bs_xstrdup(name), .value = value};
    }
}

/* ---- [[path_map]] ------------------------------------------------------------ */

static bool from_is_rooted(const char *s)
{
    return s[0] == '/' || s[0] == '\\' ||
           (isalpha((unsigned char)s[0]) && s[1] == ':' && (s[2] == '/' || s[2] == '\\'));
}

static char *normalised_from(const char *from)
{
    char *s = bs_xstrdup(from);
    for (char *q = s; *q; q++)
        if (*q == '\\')
            *q = '/';
    size_t n = strlen(s);
    while (n > 1 && s[n - 1] == '/')
        s[--n] = '\0';
    return s;
}

static void check_duplicate_rules(parser *p)
{
    const bs_config *c = p->config;
    for (size_t j = 1; j < c->path_map_count; j++) {
        const bs_path_rule *b = &c->path_map[j];
        char *bf = normalised_from(b->from);
        for (size_t i = 0; i < j; i++) {
            const bs_path_rule *a = &c->path_map[i];
            char *af = normalised_from(a->from);
            bool sonarr = a->source != BS_SOURCE_RADARR && b->source != BS_SOURCE_RADARR;
            bool radarr = a->source != BS_SOURCE_SONARR && b->source != BS_SOURCE_SONARR;
            if (bs_path_same_folder(a->from, b->from) && (sonarr || radarr)) {
                char *key = bs_xasprintf("path_map[%zu].from", j + 1);
                bs_diags_add(p->diags, BS_ERROR, key, b->line,
                             "[[path_map]] rules %zu and %zu both map \"%s\" for %s. Remove one of them.", i + 1,
                             j + 1, af, sonarr && radarr ? "Sonarr and Radarr" : sonarr ? "Sonarr" : "Radarr");
                free(key);
                free(af);
                break;
            }
            free(af);
        }
        free(bf);
    }
}

static void parse_path_rule(parser *p, size_t n, toml_datum_t t)
{
    toml_datum_t from = {0}, to = {0}, source = {0};
    for (int i = 0; i < t.u.tab.size; i++) {
        const char *name = t.u.tab.key[i];
        toml_datum_t v = t.u.tab.value[i];
        if (strcmp(name, "from") == 0)
            from = v;
        else if (strcmp(name, "to") == 0)
            to = v;
        else if (strcmp(name, "source") == 0)
            source = v;
        else {
            char *key = bs_xasprintf("path_map[%zu].%s", n, name);
            if (find_spec(top_keys, COUNT(top_keys), name))
                WARN(p, key, v, "%s in [[path_map]] rule %zu is ignored: it is a top-level setting, so move it above the first [section].",
                     name, n);
            else
                WARN(p, key, v, "Unknown key %s in [[path_map]] rule %zu is ignored. Check its spelling against the template.",
                 name, n);
            free(key);
        }
    }
    bool ok = true;
    char *key = bs_xasprintf("path_map[%zu].from", n);
    if (from.type == TOML_UNKNOWN || (from.type == TOML_STRING && from.u.str.len == 0)) {
        bs_diags_add(p->diags, BS_ERROR, key, from.lineno ? from.lineno : t.lineno,
                     "[[path_map]] rule %zu has no from. Add from = \"<folder as Sonarr or Radarr reports it>\".", n);
        ok = false;
    } else if (from.type != TOML_STRING) {
        ERR(p, key, from, "[[path_map]] rule %zu from must be a path in quotes, such as \"/data/tv\".", n);
        ok = false;
    } else if (!from_is_rooted(from.u.s)) {
        ERR(p, key, from,
            "[[path_map]] rule %zu from \"%s\" must start at the root, as Sonarr or Radarr reports it: \"/data/tv\", \"D:\\TV\" or \"\\\\nas\\media\\tv\".",
            n, from.u.s);
        ok = false;
    }
    free(key);

    key = bs_xasprintf("path_map[%zu].to", n);
    bs_path_style style = p->fs->path_style;
    char *to_path = to.type == TOML_STRING ? bs_path_internal(style, to.u.s) : NULL;
    char *why = to_path ? partial_root_problem(style, to_path) : NULL;
    if (to.type == TOML_UNKNOWN || (to.type == TOML_STRING && to.u.str.len == 0)) {
        bs_diags_add(p->diags, BS_ERROR, key, to.lineno ? to.lineno : t.lineno,
                     "[[path_map]] rule %zu has no to. Add to = \"<the same folder on the Media Share>\".", n);
        ok = false;
    } else if (why) {
        char *shown = bs_path_display(style, to_path);
        ERR(p, key, to, "[[path_map]] rule %zu to \"%s\" %s", n, shown, why);
        free(shown);
        ok = false;
    } else if (!to_path || !bs_path_is_absolute(style, to_path)) {
        ERR(p, key, to, "[[path_map]] rule %zu to \"%s\" must be an absolute path, such as \"%s\".", n,
            to.type == TOML_STRING ? to.u.s : "",
            style == BS_PATH_WINDOWS ? "D:\\TV\" or \"\\\\nas\\media\\tv" : "/var/mnt/nas/tv");
        ok = false;
    }
    free(why);
    free(key);

    bs_source_scope scope = BS_SOURCE_BOTH;
    if (source.type != TOML_UNKNOWN) {
        if (source.type == TOML_STRING && strcmp(source.u.s, "sonarr") == 0)
            scope = BS_SOURCE_SONARR;
        else if (source.type == TOML_STRING && strcmp(source.u.s, "radarr") == 0)
            scope = BS_SOURCE_RADARR;
        else {
            key = bs_xasprintf("path_map[%zu].source", n);
            ERR(p, key, source,
                "[[path_map]] rule %zu source \"%s\" must be \"sonarr\" or \"radarr\"; leave it out to apply the rule to both.",
                n, source.type == TOML_STRING ? source.u.s : "");
            free(key);
            ok = false;
        }
    }
    if (!ok) {
        free(to_path);
        return;
    }
    bs_config *c = p->config;
    c->path_map[c->path_map_count++] = (bs_path_rule){
        .from = bs_xstrdup(from.u.s),
        .to = to_path,
        .source = scope,
        .line = t.lineno ? t.lineno : from.lineno,
    };
}

static void parse_path_map(parser *p, toml_datum_t d)
{
    bool ok = d.type == TOML_ARRAY;
    for (int i = 0; ok && i < d.u.arr.size; i++)
        ok = d.u.arr.elem[i].type == TOML_TABLE;
    if (!ok) {
        ERR(p, "path_map", d, "path_map must be a list of [[path_map]] rules, each with from and to.");
        return;
    }
    p->config->path_map = bs_xcalloc((size_t)d.u.arr.size, sizeof *p->config->path_map);
    for (int i = 0; i < d.u.arr.size; i++)
        parse_path_rule(p, (size_t)i + 1, d.u.arr.elem[i]);
    check_duplicate_rules(p);
}

/* ---- [keys] ------------------------------------------------------------------ */

static void parse_keys(parser *p, toml_datum_t table)
{
    bs_config *c = p->config;
    c->keys = bs_xcalloc((size_t)table.u.tab.size, sizeof *c->keys);
    for (int i = 0; i < table.u.tab.size; i++) {
        const char *action = table.u.tab.key[i];
        toml_datum_t v = table.u.tab.value[i];
        if (find_spec(top_keys, COUNT(top_keys), action)) {
            top_level_in_section(p, "keys", action, v);
            continue;
        }
        bs_key_binding *b = &c->keys[c->key_count];
        if (!string_list(v, &b->keys, &b->key_count)) {
            char *key = bs_xasprintf("keys.%s", action);
            ERR(p, key, v, "%s must be a list of key names, such as %s = [\"Return\", \"KP_Enter\"].", key, action);
            free(key);
            continue;
        }
        b->action = bs_xstrdup(action);
        b->line = v.lineno;
        c->key_count++;
    }
}

/* ---- Top level --------------------------------------------------------------- */

static bool expect_section(parser *p, const char *name, toml_datum_t d, const char *contents)
{
    if (d.type == TOML_TABLE)
        return true;
    ERR(p, name, d, "%s must be a section: write [%s] and put %s under it.", name, name, contents);
    return false;
}

static void parse_document(parser *p, toml_datum_t top)
{
    bool seen_sonarr = false, seen_radarr = false;
    for (int i = 0; i < top.u.tab.size; i++) {
        const char *name = top.u.tab.key[i];
        toml_datum_t v = top.u.tab.value[i];
        if (strcmp(name, "sonarr") == 0) {
            seen_sonarr = true;
            if (expect_section(p, name, v, "its url and api_key"))
                parse_source(p, &SONARR, v, &p->config->sonarr);
        } else if (strcmp(name, "radarr") == 0) {
            seen_radarr = true;
            if (expect_section(p, name, v, "its url and api_key"))
                parse_source(p, &RADARR, v, &p->config->radarr);
        } else if (strcmp(name, "playback") == 0) {
            if (expect_section(p, name, v, "one setting per line"))
                parse_typed_table(p, "playback", playback_keys, COUNT(playback_keys), v);
        } else if (strcmp(name, "ui") == 0) {
            if (expect_section(p, name, v, "one setting per line"))
                parse_typed_table(p, "ui", ui_keys, COUNT(ui_keys), v);
        } else if (strcmp(name, "mpv") == 0) {
            if (expect_section(p, name, v, "one option per line"))
                parse_mpv(p, v);
        } else if (strcmp(name, "keys") == 0) {
            if (expect_section(p, name, v, "one action per line"))
                parse_keys(p, v);
        } else if (strcmp(name, "path_map") == 0) {
            parse_path_map(p, v);
        } else if (find_spec(top_keys, COUNT(top_keys), name)) {
            apply_typed_key(p, find_spec(top_keys, COUNT(top_keys), name), name, v);
        } else {
            unknown_key(p, NULL, name, v);
        }
    }
    if (!seen_sonarr)
        bs_diags_add(p->diags, BS_ERROR, "sonarr", 0,
                     "[sonarr] is missing. Add a [sonarr] section with its url and api_key (see the template).");
    if (!seen_radarr)
        bs_diags_add(p->diags, BS_ERROR, "radarr", 0,
                     "[radarr] is missing. Add a [radarr] section with its url and api_key (see the template).");
}

static void set_defaults(bs_config *c)
{
    c->watched_threshold = DEFAULT_WATCHED_THRESHOLD;
    c->missing_grace_ms = DEFAULT_MISSING_GRACE_MS;
    c->quick_check_interval_ms = DEFAULT_QUICK_CHECK_MS;
    c->full_sweep_interval_ms = DEFAULT_FULL_SWEEP_MS;
    c->log_level = DEFAULT_LOG_LEVEL;
    c->playback.auto_play = DEFAULT_AUTO_PLAY;
    c->playback.still_watching_after = DEFAULT_STILL_WATCHING_AFTER;
    c->playback.credits_fallback_ms = DEFAULT_CREDITS_FALLBACK_MS;
    c->playback.subtitle_languages.items = bs_xcalloc(1, sizeof(char *));
    c->playback.subtitle_languages.items[0] = bs_xstrdup(DEFAULT_SUBTITLE_LANGUAGE);
    c->playback.subtitle_languages.count = 1;
    c->playback.refresh_rate_switching = DEFAULT_REFRESH_RATE_SWITCHING;
    c->playback.relock_delay_film_ms = DEFAULT_RELOCK_FILM_MS;
    c->playback.relock_delay_60_ms = DEFAULT_RELOCK_60_MS;
    c->playback.relock_delay_59_60_ms = DEFAULT_RELOCK_59_60_MS;
    c->playback.relock_delay_hdr_ms = DEFAULT_RELOCK_HDR_MS;
    c->playback.cache_mb = DEFAULT_CACHE_MB;
    c->playback.hdr_output = DEFAULT_HDR_OUTPUT;
    c->playback.hdr_switching = DEFAULT_HDR_SWITCHING;
    c->ui.fullscreen = DEFAULT_FULLSCREEN;
    c->ui.accent = BS_ACCENT_DEFAULT;
}

static void free_source(bs_source_config *s)
{
    free(s->url);
    free(s->api_key);
    free(s->api_key_file);
}

static void config_free(bs_config *c)
{
    if (!c)
        return;
    free(c->path);
    free_source(&c->sonarr);
    free_source(&c->radarr);
    free_strings(c->playback.audio_languages.items, c->playback.audio_languages.count);
    free_strings(c->playback.subtitle_languages.items, c->playback.subtitle_languages.count);
    for (size_t i = 0; i < c->mpv_count; i++) {
        free((char *)c->mpv[i].name);
        free((char *)c->mpv[i].value);
    }
    free(c->mpv);
    for (size_t i = 0; i < c->path_map_count; i++) {
        free(c->path_map[i].from);
        free(c->path_map[i].to);
    }
    free(c->path_map);
    for (size_t i = 0; i < c->key_count; i++) {
        free(c->keys[i].action);
        free_strings(c->keys[i].keys, c->keys[i].key_count);
    }
    free(c->keys);
    free(c);
}

/* A BOM for UTF-16, or a NUL in the first bytes: not something TOML reads. */
static bool config_is_utf16(const char *text, size_t len)
{
    if (len >= 2 && (memcmp(text, "\xFF\xFE", 2) == 0 || memcmp(text, "\xFE\xFF", 2) == 0))
        return true;
    return memchr(text, '\0', len < 64 ? len : 64) != NULL;
}

bs_config_result *bs_config_load(const bs_fs_port *fs, const char *home, const char *account, const char *path,
                                 bool flatpak)
{
    bs_config_result *result = bs_xcalloc(1, sizeof *result);
    bs_fs_stat st;
    char *text = NULL;
    size_t len = 0;
    int err = fs->stat(fs->self, path, &st);
    if (!err)
        err = fs->read_file(fs->self, path, &text, &len);
    char *shown = bs_path_display(fs->path_style, path);
    if (err) {
        bs_diags_add(&result->diags, BS_ERROR, "", 0,
                     "The config file %s can't be read (%s). Check that it exists and that bigscreen may read it.",
                     shown, bs_fs_strerror(err));
        free(shown);
        return result;
    }
    if (st.others_can_read) {
        char *fix = private_command(fs->path_style, shown, account, false);
        bs_diags_add(&result->diags, BS_WARNING, "", 0,
                     "The config file %s is readable by other users, who can see your API keys. Run %s.", shown, fix);
        free(fix);
    }

    toml_option_t opt = toml_default_option();
    opt.check_utf8 = true;
    toml_set_option(opt);
    toml_result_t toml = toml_parse(text, (int)len);
    bool utf16 = config_is_utf16(text, len);
    free(text);
    if (!toml.ok) {
        int line = 0;
        const char *reason = toml.errmsg;
        int used = 0;
        if (sscanf(reason, "(line %d) %n", &line, &used) >= 1 && used > 0)
            reason += used; /* the line travels in the diagnostic, which the report appends once */
        if (utf16)
            bs_diags_add(&result->diags, BS_ERROR, "", 0,
                         "The config file %s isn't plain text: it looks like UTF-16. Save it as UTF-8 and try again.",
                         shown);
        else
            bs_diags_add(&result->diags, BS_ERROR, "", line, "The config file %s isn't valid TOML: %s. Fix that line.",
                         shown, reason);
        toml_free(toml);
        free(shown);
        return result;
    }
    free(shown);

    bs_config *config = bs_xcalloc(1, sizeof *config);
    config->path = bs_xstrdup(path);
    set_defaults(config);
    parser p = {
        .fs = fs,
        .home = home,
        .account = account,
        .path = path,
        .config_dir = bs_path_dirname(fs->path_style, path),
        .flatpak = flatpak,
        .config = config,
        .diags = &result->diags,
    };
    parse_document(&p, toml.toptab);
    toml_free(toml);
    free(p.config_dir);

    if (bs_diags_count(&result->diags, BS_ERROR))
        config_free(config);
    else
        result->config = config;
    return result;
}

char *bs_toml_basic_string(const char *s)
{
    /* Each byte takes at most 6 (\uXXXX), plus the quotes and the NUL. */
    char *out = bs_xmalloc(6 * strlen(s) + 3), *q = out;
    *q++ = '"';
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            *q++ = '\\';
            *q++ = (char)c;
        } else if (c == '\n') {
            *q++ = '\\';
            *q++ = 'n';
        } else if (c == '\t') {
            *q++ = '\\';
            *q++ = 't';
        } else if (c < 0x20 || c == 0x7f) {
            q += snprintf(q, 7, "\\u%04X", (unsigned)c);
        } else {
            *q++ = (char)c;
        }
    }
    *q++ = '"';
    *q = '\0';
    return out;
}

void bs_config_result_free(bs_config_result *result)
{
    if (!result)
        return;
    config_free((bs_config *)result->config);
    bs_diags_clear(&result->diags);
    free(result);
}

int bs_config_write_template(const bs_fs_port *fs, const char *path)
{
    char *dir = bs_path_dirname(fs->path_style, path);
    int err = fs->make_dirs(fs->self, dir, 0700);
    free(dir);
    if (err)
        return err;
    const char *tpl = bs_config_template(fs->path_style);
    return fs->create_file(fs->self, path, tpl, strlen(tpl), 0600);
}
