/* Config: values, defaults, and every validation message. */
#include <errno.h>
#include <stdlib.h>

#include "../test.h"
#include "core/input_mapper.h"
#include "harness.h"
#include "harness_os.h"

#define SOURCES                                                                            \
    "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"                         \
    "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"

static const bs_diag *find_diag(const bs_config_result *r, bs_severity sev, const char *key)
{
    for (size_t i = 0; i < r->diags.count; i++)
        if (r->diags.items[i].severity == sev && strcmp(r->diags.items[i].key, key) == 0)
            return &r->diags.items[i];
    return NULL;
}

static void dump(const bs_config_result *r)
{
    for (size_t i = 0; i < r->diags.count; i++)
        fprintf(stderr, "    %s [%s] %s\n", r->diags.items[i].severity == BS_ERROR ? "error" : "warning",
                r->diags.items[i].key, r->diags.items[i].message);
}

/* Expects exactly one diagnostic at `key`, whose message names the key and
 * contains `fix`. */
#define EXPECT_DIAG(r, sev, key, fix)                                                      \
    do {                                                                                   \
        const bs_diag *d_ = find_diag((r), (sev), (key));                                  \
        CHECK_AT(d_ != NULL, __FILE__, __LINE__, "no %s at \"%s\"",                        \
                 (sev) == BS_ERROR ? "error" : "warning", (key));                          \
        if (!d_)                                                                           \
            dump(r);                                                                       \
        else                                                                               \
            CHECK_CONTAINS(d_->message, (fix));                                            \
    } while (0)

#define EXPECT_ERROR(r, key, fix)                                                          \
    do {                                                                                   \
        CHECK((r)->config == NULL);                                                        \
        EXPECT_DIAG(r, BS_ERROR, key, fix);                                                \
    } while (0)

#define EXPECT_OK(r)                                                                       \
    do {                                                                                   \
        CHECK_AT((r)->config != NULL, __FILE__, __LINE__, "config has errors");           \
        if (!(r)->config)                                                                  \
            dump(r);                                                                       \
    } while (0)

static const bs_config_result *load(test_env *env, const char *toml)
{
    return test_env_load_config(env, toml);
}

/* Exactly the amber the UI always drew (1.0, 0.74, 0.36), not its nearest bytes. */
static bool is_default_accent(bs_rgb c) { return c.r == 1.0f && c.g == 0.74f && c.b == 0.36f; }

/* ---- Defaults --------------------------------------------------------------- */

static void test_minimal_config_is_fully_defaulted(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES);
    EXPECT_OK(r);
    CHECK_INT(r->diags.count, 0);
    const bs_config *c = r->config;
    if (c) {
        CHECK_STR(c->sonarr.url, "http://nas:8989");
        CHECK_STR(c->sonarr.api_key, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
        CHECK_STR(c->radarr.url, "http://nas:7878");
        CHECK_STR(c->radarr.api_key, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
        CHECK(c->watched_threshold == 90.0);
        CHECK_INT(c->missing_grace_ms, 3LL * 24 * 3600 * 1000);
        CHECK_INT(c->quick_check_interval_ms, 15LL * 60 * 1000);
        CHECK_INT(c->full_sweep_interval_ms, 24LL * 3600 * 1000);
        CHECK_INT(c->log_level, BS_LOG_INFO);
        CHECK(c->playback.auto_play);
        CHECK_INT(c->playback.still_watching_after, 3);
        CHECK_INT(c->playback.credits_fallback_ms, 15000);
        CHECK_INT(c->playback.audio_languages.count, 0);
        CHECK_INT(c->playback.subtitle_languages.count, 1);
        if (c->playback.subtitle_languages.count == 1)
            CHECK_STR(c->playback.subtitle_languages.items[0], "en");
        CHECK(c->playback.refresh_rate_switching);
        CHECK_INT(c->playback.relock_delay_film_ms, 5500);
        CHECK_INT(c->playback.relock_delay_60_ms, 4500);
        CHECK_INT(c->playback.relock_delay_59_60_ms, 4000);
        CHECK_INT(c->playback.relock_delay_hdr_ms, 8000);
        CHECK_INT(c->playback.cache_mb, 500);
        CHECK(is_default_accent(c->ui.accent));
        CHECK_INT(c->mpv_count, 0);
        CHECK_INT(c->path_map_count, 0);
        CHECK_INT(c->key_count, 0);
        CHECK_STR(c->path, env->config_path);
    }
    test_env_free(env);
}

static void test_trailing_slash_is_dropped_from_urls(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r =
        load(env, "[sonarr]\nurl = \"https://tv.example/sonarr/\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"
                  "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    EXPECT_OK(r);
    if (r->config)
        CHECK_STR(r->config->sonarr.url, "https://tv.example/sonarr");
    test_env_free(env);
}

/* ---- Every key, set ---------------------------------------------------------- */

static void test_every_key_can_be_set(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env,
        "watched_threshold = 85.5\n"
        "missing_grace = \"1d12h\"\n"
        "quick_check_interval = \"5m\"\n"
        "full_sweep_interval = \"12h\"\n"
        "log_level = \"debug\"\n"
        SOURCES
        "[playback]\n"
        "auto_play = false\n"
        "still_watching_after = 0\n"
        "credits_fallback = \"45s\"\n"
        "audio_languages = [\"ja\", \"en\"]\n"
        "subtitle_languages = [\"en\", \"de\"]\n"
        "refresh_rate_switching = false\n"
        "relock_delay_film = \"6s\"\n"
        "relock_delay_60 = \"4.25s\"\n"
        "relock_delay_59_60 = \"3500ms\"\n"
        "cache_mb = 1024\n"
        "[ui]\n"
        "accent = \"#3CC8C8\"\n"
        "[mpv]\n"
        "sub-font-size = 52\n"
        "deband = true\n"
        "tone-mapping = \"bt.2390\"\n"
        "[[path_map]]\nfrom = \"/data/tv\"\nto = \"/var/mnt/nas/tv\"\nsource = \"sonarr\"\n"
        "[[path_map]]\nfrom = 'D:\\Movies'\nto = \"/var/mnt/nas/movies\"\n"
        "[keys]\n"
        "select = [\"Return\", \"KP_Enter\"]\n"
        "back = [\"Escape\", \"scancode:158\"]\n");
    EXPECT_OK(r);
    CHECK_INT(r->diags.count, 0);
    const bs_config *c = r->config;
    if (!c) {
        test_env_free(env);
        return;
    }
    CHECK(c->watched_threshold == 85.5);
    CHECK_INT(c->missing_grace_ms, 36LL * 3600 * 1000);
    CHECK_INT(c->quick_check_interval_ms, 5LL * 60 * 1000);
    CHECK_INT(c->full_sweep_interval_ms, 12LL * 3600 * 1000);
    CHECK_INT(c->log_level, BS_LOG_DEBUG);
    CHECK(!c->playback.auto_play);
    CHECK_INT(c->playback.still_watching_after, 0);
    CHECK_INT(c->playback.credits_fallback_ms, 45000);
    CHECK_INT(c->playback.audio_languages.count, 2);
    if (c->playback.audio_languages.count == 2) {
        CHECK_STR(c->playback.audio_languages.items[0], "ja");
        CHECK_STR(c->playback.audio_languages.items[1], "en");
    }
    CHECK_INT(c->playback.subtitle_languages.count, 2);
    CHECK(!c->playback.refresh_rate_switching);
    CHECK_INT(c->playback.relock_delay_film_ms, 6000);
    CHECK_INT(c->playback.relock_delay_60_ms, 4250);
    CHECK_INT(c->playback.relock_delay_59_60_ms, 3500);
    CHECK_INT(c->playback.cache_mb, 1024);
    CHECK(c->ui.accent.r == 0x3C / 255.0f && c->ui.accent.g == 0xC8 / 255.0f && c->ui.accent.b == 0xC8 / 255.0f);

    CHECK_INT(c->mpv_count, 3);
    if (c->mpv_count == 3) {
        CHECK_STR(c->mpv[0].name, "sub-font-size");
        CHECK_STR(c->mpv[0].value, "52");
        CHECK_STR(c->mpv[1].name, "deband");
        CHECK_STR(c->mpv[1].value, "yes");
        CHECK_STR(c->mpv[2].name, "tone-mapping");
        CHECK_STR(c->mpv[2].value, "bt.2390");
    }

    CHECK_INT(c->path_map_count, 2);
    if (c->path_map_count == 2) {
        CHECK_STR(c->path_map[0].from, "/data/tv");
        CHECK_STR(c->path_map[0].to, "/var/mnt/nas/tv");
        CHECK_INT(c->path_map[0].source, BS_SOURCE_SONARR);
        CHECK_STR(c->path_map[1].from, "D:\\Movies");
        CHECK_INT(c->path_map[1].source, BS_SOURCE_BOTH);
    }

    CHECK_INT(c->key_count, 2);
    if (c->key_count == 2) {
        CHECK_STR(c->keys[0].action, "select");
        CHECK_INT(c->keys[0].key_count, 2);
        CHECK_STR(c->keys[1].action, "back");
        CHECK_STR(c->keys[1].keys[1], "scancode:158");
    }
    test_env_free(env);
}

/* Codex UX8: the [keys] line `bigscreen keys` suggests reads back as the
 * same key name, for SDL's names that need escaping ("\\", "\"") as for a
 * plain and a non-ASCII one. */
static void test_ux8_suggested_keys_line_round_trips(void)
{
    const char *names[] = {"\\", "\"", "Return", "\xc3\xa9" /* é */};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        test_env *env = test_env_new();
        char *line = bs_keys_suggestion("select", names[i], 0, false);
        char *toml = bs_xasprintf(SOURCES "[keys]\n%s\n", line);
        const bs_config_result *r = load(env, toml);
        EXPECT_OK(r);
        if (r->config) {
            CHECK_INT(r->config->key_count, 1);
            if (r->config->key_count == 1 && r->config->keys[0].key_count == 1) {
                CHECK_STR(r->config->keys[0].action, "select");
                CHECK_STR(r->config->keys[0].keys[0], names[i]);
            } else {
                CHECK_AT(false, __FILE__, __LINE__, "%s gave no single key", line);
            }
        }
        free(toml);
        free(line);
        test_env_free(env);
    }
}

/* ---- Catalog Sources ------------------------------------------------------- */

static void test_missing_sections_are_errors(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "log_level = \"info\"\n");
    EXPECT_ERROR(r, "sonarr", "Add a [sonarr] section");
    EXPECT_ERROR(r, "radarr", "Add a [radarr] section");
    test_env_free(env);
}

static void test_missing_url_and_key_are_errors(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r =
        load(env, "[sonarr]\n[radarr]\nurl = \"http://nas:7878\"\napi_key = \"\"\n");
    EXPECT_ERROR(r, "sonarr.url", "sonarr.url is missing. Add url = \"http://<host>:8989\" under [sonarr].");
    EXPECT_ERROR(r, "sonarr.api_key", "sonarr.api_key is missing");
    EXPECT_ERROR(r, "sonarr.api_key", "api_key_file");
    EXPECT_ERROR(r, "radarr.api_key", "radarr.api_key is missing");
    CHECK(find_diag(r, BS_ERROR, "radarr.url") == NULL);
    test_env_free(env);
}

static void test_url_must_be_http(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r =
        load(env, "[sonarr]\nurl = \"nas:8989\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"
                  "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    EXPECT_ERROR(r, "sonarr.url", "sonarr.url \"nas:8989\" must start with http:// or https://");
    test_env_free(env);
}

static void test_api_key_and_key_file_together_is_an_error(void)
{
    test_env *env = test_env_new();
    const char *key = test_env_write(env, "sonarr.key", "abc\n", 0600);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\napi_key_file = \"%s\"\n"
                              "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n", key);
    const bs_config_result *r = load(env, toml);
    EXPECT_ERROR(r, "sonarr.api_key_file", "Keep only one of them");
    free(toml);
    test_env_free(env);
}

static void test_api_key_file_is_read_and_trimmed(void)
{
    test_env *env = test_env_new();
    const char *key = test_env_write(env, "keys/radarr.key", "  0f9e8d7c6b5a49382716f5e4d3c2b1a0\n", 0600);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"
                              "[radarr]\nurl = \"http://nas:7878\"\napi_key_file = \"%s\"\n", key);
    const bs_config_result *r = load(env, toml);
    EXPECT_OK(r);
    CHECK_INT(r->diags.count, 0);
    if (r->config) {
        CHECK_STR(r->config->radarr.api_key, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
        CHECK_STR(r->config->radarr.api_key_file, key);
    }
    free(toml);
    test_env_free(env);
}

static void test_relative_api_key_file_is_next_to_the_config(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "config/bigscreen/sonarr.key", "a1b2c3d4e5f60718293a4b5c6d7e8f90", 0600);
    const bs_config_result *r =
        load(env, "[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"sonarr.key\"\n"
                  "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    EXPECT_OK(r);
    if (r->config)
        CHECK_STR(r->config->sonarr.api_key, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
    test_env_free(env);
}

static void test_unreadable_or_empty_api_key_file_is_an_error(void)
{
    test_env *env = test_env_new();
    const char *empty = test_env_write(env, "empty.key", " \n", 0600);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"%s/nope.key\"\n"
                              "[radarr]\nurl = \"http://nas:7878\"\napi_key_file = \"%s\"\n",
                              env->root, empty);
    const bs_config_result *r = load(env, toml);
    EXPECT_ERROR(r, "sonarr.api_key_file", "can't be read (No such file or directory). Check the path and its permissions.");
    EXPECT_ERROR(r, "radarr.api_key_file", "is empty. Put the Radarr API key in it.");
    free(toml);
    test_env_free(env);
}

static void test_api_key_file_denied_by_the_fs_is_an_error(void)
{
    test_env *env = test_env_new();
    const char *key = test_env_write(env, "denied.key", "k", 0600);
    fake_fs_fail(&env->fs, key, EACCES);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"%s\"\n"
                              "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n", key);
    const bs_config_result *r = load(env, toml);
    EXPECT_ERROR(r, "sonarr.api_key_file", "(Permission denied)");
    free(toml);
    test_env_free(env);
}

/* ---- Permissions ------------------------------------------------------------ */
/* Through the fake fs's others_can_read, so the same tests run on every OS;
 * the path style picks the fix. The Windows ones are with the windows paths
 * below. */

static void test_readable_config_warns_but_loads(void)
{
    test_env *env = test_env_new();
    const char *path = test_env_write(env, "config/bigscreen/config.toml", SOURCES, 0600);
    fake_fs_readable_by_others(&env->fs, path);
    bs_config_result *r = bs_config_load(&env->fs.port, NULL, NULL, path, false);
    EXPECT_OK(r);
    char *want = bs_xasprintf("The config file %s is readable by other users, who can see your API keys. "
                              "Run chmod 600 %s.", path, path);
    EXPECT_DIAG(r, BS_WARNING, "", want);
    free(want);
    bs_config_result_free(r);
    test_env_free(env);
}

static void test_readable_key_file_warns(void)
{
    test_env *env = test_env_new();
    const char *key = test_env_write(env, "world.key", "a1b2c3d4e5f60718293a4b5c6d7e8f90", 0600);
    fake_fs_readable_by_others(&env->fs, key);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"%s\"\n"
                              "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n", key);
    const bs_config_result *r = load(env, toml);
    EXPECT_OK(r);
    char *want = bs_xasprintf("sonarr.api_key_file \"%s\" is readable by other users. Run chmod 600 \"%s\".", key, key);
    EXPECT_DIAG(r, BS_WARNING, "sonarr.api_key_file", want);
    free(want);
    free(toml);
    test_env_free(env);
}

static void test_private_files_do_not_warn(void)
{
    test_env *env = test_env_new();
    const char *key = test_env_write(env, "private.key", "a1b2c3d4e5f60718293a4b5c6d7e8f90", 0600);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"%s\"\n"
                              "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n", key);
    const bs_config_result *r = load(env, toml);
    EXPECT_OK(r);
    CHECK_INT(bs_diags_count(&r->diags, BS_WARNING), 0);
    free(toml);
    test_env_free(env);
}

/* ---- Unknown keys ----------------------------------------------------------- */

static void test_unknown_keys_warn_and_do_not_fail(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env,
        "colour = \"amber\"\n" SOURCES "[playback]\nautoplay = true\n[sonarr2]\nurl = \"x\"\n"
        "[[path_map]]\nfrom = \"/a\"\nto = \"/b\"\nsorce = \"sonarr\"\n");
    EXPECT_OK(r);
    CHECK_INT(bs_diags_count(&r->diags, BS_ERROR), 0);
    EXPECT_DIAG(r, BS_WARNING, "colour", "Unknown key colour is ignored. Check its spelling against the template.");
    EXPECT_DIAG(r, BS_WARNING, "playback.autoplay", "Unknown key playback.autoplay is ignored.");
    EXPECT_DIAG(r, BS_WARNING, "sonarr2", "Unknown section [sonarr2] is ignored.");
    EXPECT_DIAG(r, BS_WARNING, "path_map[1].sorce", "Unknown key sorce in [[path_map]] rule 1 is ignored.");
    test_env_free(env);
}

/* log_level is top-level; a [log] table gets a warning that says so. */
static void test_log_section_points_at_log_level(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[log]\nlevel = \"debug\"\n");
    EXPECT_OK(r);
    CHECK_INT(r->config->log_level, BS_LOG_INFO);
    EXPECT_DIAG(r, BS_WARNING, "log",
                "Unknown section [log] is ignored. Write log_level = \"debug\" (or \"info\", \"warn\", \"error\") as a "
                "top-level setting, above the first [section].");
    test_env_free(env);
}

static void test_unknown_key_in_source_section_warns(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\napikey = \"x\"\n"
                  "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    EXPECT_OK(r);
    EXPECT_DIAG(r, BS_WARNING, "sonarr.apikey", "Unknown key sonarr.apikey is ignored.");
    test_env_free(env);
}

static void test_top_level_key_inside_a_section_says_to_move_it(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "watched_threshold = 80\n");
    EXPECT_OK(r);
    EXPECT_DIAG(r, BS_WARNING, "radarr.watched_threshold",
                "radarr.watched_threshold is ignored: watched_threshold is a top-level setting, so move it above the first [section].");
    test_env_free(env);
}

/* ---- Tunables: types and ranges --------------------------------------------- */

static void test_watched_threshold_range(void)
{
    const char *bad[] = {"49", "100.5", "120"};
    for (size_t i = 0; i < 3; i++) {
        test_env *env = test_env_new();
        char *toml = bs_xasprintf("watched_threshold = %s\n" SOURCES, bad[i]);
        const bs_config_result *r = load(env, toml);
        EXPECT_ERROR(r, "watched_threshold", "must be between 50 and 100. Set it to a percentage such as 90.");
        free(toml);
        test_env_free(env);
    }
    const char *good[] = {"50", "100", "72.5"};
    for (size_t i = 0; i < 3; i++) {
        test_env *env = test_env_new();
        char *toml = bs_xasprintf("watched_threshold = %s\n" SOURCES, good[i]);
        EXPECT_OK(load(env, toml));
        free(toml);
        test_env_free(env);
    }
}

static void test_wrong_types_name_the_expected_type(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env,
        "watched_threshold = \"90%\"\nlog_level = 3\nquick_check_interval = 15\n" SOURCES
        "[playback]\nauto_play = \"yes\"\nstill_watching_after = 2.5\n"
        "audio_languages = \"en\"\nsubtitle_languages = [\"en\", 4]\n");
    EXPECT_ERROR(r, "watched_threshold", "watched_threshold must be a number, such as 90.");
    EXPECT_ERROR(r, "log_level", "log_level must be one of \"error\", \"warn\", \"info\" or \"debug\".");
    EXPECT_ERROR(r, "quick_check_interval", "quick_check_interval must be a duration in quotes with a unit, such as \"15m\".");
    EXPECT_ERROR(r, "playback.auto_play", "playback.auto_play must be true or false.");
    EXPECT_ERROR(r, "playback.still_watching_after", "playback.still_watching_after must be a whole number, such as 3.");
    EXPECT_ERROR(r, "playback.audio_languages", "playback.audio_languages must be a list of language codes, such as [\"en\"].");
    EXPECT_ERROR(r, "playback.subtitle_languages", "must be a list of language codes");
    test_env_free(env);
}

static void test_wrong_type_reports_the_line(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "\n\nlog_level = 3\n" SOURCES);
    const bs_diag *d = find_diag(r, BS_ERROR, "log_level");
    CHECK(d != NULL);
    if (d)
        CHECK_INT(d->line, 3);
    test_env_free(env);
}

static void test_durations_need_units(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "missing_grace = \"3\"\nfull_sweep_interval = \"a day\"\n" SOURCES);
    EXPECT_ERROR(r, "missing_grace", "missing_grace \"3\" isn't a duration. Write it with a unit, such as \"3d\".");
    EXPECT_ERROR(r, "full_sweep_interval", "full_sweep_interval \"a day\" isn't a duration. Write it with a unit, such as \"24h\".");
    test_env_free(env);
}

static void test_duration_units(void)
{
    struct { const char *text; int64_t ms; } cases[] = {
        {"90s", 90000}, {"1h30m", 5400000}, {"1d", 86400000}, {"1.5h", 5400000}, {"61000ms", 61000},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        test_env *env = test_env_new();
        char *toml = bs_xasprintf("quick_check_interval = \"%s\"\n" SOURCES, cases[i].text);
        const bs_config_result *r = load(env, toml);
        EXPECT_OK(r);
        if (r->config)
            CHECK_INT(r->config->quick_check_interval_ms, cases[i].ms);
        free(toml);
        test_env_free(env);
    }
}

static void test_duration_ranges(void)
{
    struct { const char *line; const char *key; const char *fix; } cases[] = {
        {"quick_check_interval = \"30s\"", "quick_check_interval",
         "quick_check_interval is \"30s\" but must be between 1m and 1d. Set it to a duration such as \"15m\"."},
        {"full_sweep_interval = \"30m\"", "full_sweep_interval",
         "full_sweep_interval is \"30m\" but must be between 1h and 30d. Set it to a duration such as \"24h\"."},
        {"missing_grace = \"400d\"", "missing_grace", "must be between 0s and 365d"},
        {"[playback]\ncredits_fallback = \"11m\"", "playback.credits_fallback", "must be between 0s and 10m"},
        {"[playback]\nrelock_delay_film = \"31s\"", "playback.relock_delay_film", "must be between 0s and 30s"},
        {"[playback]\nrelock_delay_60 = \"1m\"", "playback.relock_delay_60", "must be between 0s and 30s"},
        {"[playback]\nrelock_delay_59_60 = \"40s\"", "playback.relock_delay_59_60", "must be between 0s and 30s"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        test_env *env = test_env_new();
        char *toml = cases[i].line[0] == '['
                         ? bs_xasprintf(SOURCES "%s\n", cases[i].line)
                         : bs_xasprintf("%s\n" SOURCES, cases[i].line);
        const bs_config_result *r = load(env, toml);
        EXPECT_ERROR(r, cases[i].key, cases[i].fix);
        free(toml);
        test_env_free(env);
    }
}

static void test_duration_edges_are_allowed(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "quick_check_interval = \"1m\"\nmissing_grace = \"0s\"\n"
                                       "full_sweep_interval = \"1h\"\n" SOURCES);
    EXPECT_OK(r);
    test_env_free(env);
}

static void test_log_level_values(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "log_level = \"loud\"\n" SOURCES);
    EXPECT_ERROR(r, "log_level", "log_level \"loud\" isn't a log level. Use \"error\", \"warn\", \"info\" or \"debug\".");
    test_env_free(env);
}

static void test_still_watching_range(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[playback]\nstill_watching_after = -1\n");
    EXPECT_ERROR(r, "playback.still_watching_after", "is -1 but must be between 0 and 50. Set it to 3, or 0 to never ask.");
    test_env_free(env);
}

/* Ticket 30: the read-ahead cache, MiB; 0 leaves mpv on cache=auto. */
static void test_cache_mb_range_and_type(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[playback]\ncache_mb = 0\n");
    EXPECT_OK(r);
    if (r->config)
        CHECK_INT(r->config->playback.cache_mb, 0);
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[playback]\ncache_mb = 4096\n");
    EXPECT_OK(r);
    if (r->config)
        CHECK_INT(r->config->playback.cache_mb, 4096);
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[playback]\ncache_mb = 4097\n");
    EXPECT_ERROR(r, "playback.cache_mb",
                 "playback.cache_mb is 4097 but must be between 0 and 4096. Set it to 500, or 0 to leave the "
                 "cache to mpv (cache=auto).");
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[playback]\ncache_mb = -1\n");
    EXPECT_ERROR(r, "playback.cache_mb", "playback.cache_mb is -1 but must be between 0 and 4096.");
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[playback]\ncache_mb = \"500MB\"\n");
    EXPECT_ERROR(r, "playback.cache_mb", "playback.cache_mb must be a whole number, such as 500.");
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[playback]\ncache_mb = 512.5\n");
    EXPECT_ERROR(r, "playback.cache_mb", "playback.cache_mb must be a whole number, such as 500.");
    test_env_free(env);
}

/* [ui] fullscreen (Windows ticket 34): the start-up mode. */
static void test_ui_fullscreen(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES);
    EXPECT_OK(r);
    if (r->config)
        CHECK(r->config->ui.fullscreen); /* the default */
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[ui]\nfullscreen = false\n");
    EXPECT_OK(r);
    if (r->config)
        CHECK(!r->config->ui.fullscreen);
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[ui]\nfullscreen = \"yes\"\n");
    EXPECT_ERROR(r, "ui.fullscreen", "ui.fullscreen must be true or false.");
    test_env_free(env);
}

/* Windows ticket 33: [ui] accent, as "#RRGGBB", "RRGGBB" or [r, g, b]. */
static void test_accent_spellings(void)
{
    static const char *const teal[] = {
        "[ui]\naccent = \"#3CC8C8\"\n",
        "[ui]\naccent = \"3cc8c8\"\n",
        "[ui]\naccent = [60, 200, 200]\n",
    };
    for (size_t i = 0; i < sizeof teal / sizeof teal[0]; i++) {
        test_env *env = test_env_new();
        char *toml = bs_xasprintf(SOURCES "%s", teal[i]);
        const bs_config_result *r = load(env, toml);
        EXPECT_OK(r);
        CHECK_INT(r->diags.count, 0);
        if (r->config) {
            bs_rgb c = r->config->ui.accent;
            CHECK(c.r == 60 / 255.0f && c.g == 200 / 255.0f && c.b == 200 / 255.0f);
        }
        free(toml);
        test_env_free(env);
    }

    /* The default's own spelling, either way, is the default exactly. */
    static const char *const amber[] = {
        "[ui]\naccent = \"#FFBD5C\"\n",
        "[ui]\naccent = \"ffbd5c\"\n",
        "[ui]\naccent = [255, 189, 92]\n",
        "[ui]\n",
    };
    for (size_t i = 0; i < sizeof amber / sizeof amber[0]; i++) {
        test_env *env = test_env_new();
        char *toml = bs_xasprintf(SOURCES "%s", amber[i]);
        const bs_config_result *r = load(env, toml);
        EXPECT_OK(r);
        CHECK_INT(r->diags.count, 0);
        if (r->config)
            CHECK(is_default_accent(r->config->ui.accent));
        free(toml);
        test_env_free(env);
    }

    /* The edges of the range. */
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[ui]\naccent = [0, 255, 0]\n");
    EXPECT_OK(r);
    if (r->config)
        CHECK(r->config->ui.accent.r == 0 && r->config->ui.accent.g == 1.0f && r->config->ui.accent.b == 0);
    test_env_free(env);
}

/* A bad accent only changes the look: it warns, naming the key, and the
 * amber stays. */
static void test_bad_accent_warns_and_keeps_the_default(void)
{
    static const struct {
        const char *toml, *says;
    } cases[] = {
        {"accent = \"teal\"", "ui.accent \"teal\" isn't a colour. Write it as \"#RRGGBB\", such as \"#FFBD5C\"."},
        {"accent = \"#3CC8C\"", "ui.accent \"#3CC8C\" isn't a colour."},
        {"accent = \"#3CC8C8F\"", "ui.accent \"#3CC8C8F\" isn't a colour."},
        {"accent = \"#GG0000\"", "ui.accent \"#GG0000\" isn't a colour."},
        {"accent = \"\"", "ui.accent \"\" isn't a colour."},
        {"accent = \"##3CC8C8\"", "ui.accent \"##3CC8C8\" isn't a colour."},
        {"accent = [60, 200]", "ui.accent must list three whole numbers, red, green and blue, such as [255, 189, 92]."},
        {"accent = [60, 200, 200, 1]", "ui.accent must list three whole numbers"},
        {"accent = [0.2, 0.8, 0.8]", "ui.accent must list three whole numbers"},
        {"accent = [\"3C\", \"C8\", \"C8\"]", "ui.accent must list three whole numbers"},
        {"accent = [256, 0, 0]", "ui.accent [256, 0, 0] has a value outside 0-255."},
        {"accent = [0, -1, 0]", "ui.accent [0, -1, 0] has a value outside 0-255."},
        {"accent = 4000000", "ui.accent must be a colour, \"#RRGGBB\" in quotes or [red, green, blue]"},
        {"accent = true", "ui.accent must be a colour"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        test_env *env = test_env_new();
        char *toml = bs_xasprintf(SOURCES "[ui]\n%s\n", cases[i].toml);
        const bs_config_result *r = load(env, toml);
        EXPECT_OK(r);
        EXPECT_DIAG(r, BS_WARNING, "ui.accent", cases[i].says);
        EXPECT_DIAG(r, BS_WARNING, "ui.accent", "Using the default amber.");
        CHECK_INT(r->diags.count, 1);
        if (r->config)
            CHECK(is_default_accent(r->config->ui.accent));
        free(toml);
        test_env_free(env);
    }

    /* [ui] must be a section, like the others. */
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "ui = \"#3CC8C8\"\n" SOURCES);
    EXPECT_ERROR(r, "ui", "ui must be a section: write [ui] and put one setting per line under it.");
    test_env_free(env);
}

static void test_empty_language_code_is_an_error(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[playback]\nsubtitle_languages = [\"\"]\n");
    EXPECT_ERROR(r, "playback.subtitle_languages", "must be a list of language codes");
    test_env_free(env);
}

/* ---- [mpv] ------------------------------------------------------------------ */

static void test_mpv_values_must_be_scalars(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[mpv]\nvf = [\"a\", \"b\"]\n");
    EXPECT_ERROR(r, "mpv.vf", "mpv.vf must be a string, a number or true/false, such as vf = \"format:dolbyvision=no\".");
    test_env_free(env);
}

static void test_mpv_must_be_a_table(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "mpv = \"fast\"\n" SOURCES);
    EXPECT_ERROR(r, "mpv", "mpv must be a section: write [mpv] and put one option per line under it.");
    test_env_free(env);
}

/* ---- [[path_map]] ----------------------------------------------------------- */

static void test_path_map_rule_errors(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env,
        SOURCES
        "[[path_map]]\nto = \"/var/mnt/tv\"\n"
        "[[path_map]]\nfrom = \"/data/movies\"\n"
        "[[path_map]]\nfrom = \"/data/x\"\nto = \"relative/x\"\n"
        "[[path_map]]\nfrom = \"/data/y\"\nto = \"/y\"\nsource = \"plex\"\n");
    EXPECT_ERROR(r, "path_map[1].from", "[[path_map]] rule 1 has no from. Add from = \"<folder as Sonarr or Radarr reports it>\".");
    EXPECT_ERROR(r, "path_map[2].to", "[[path_map]] rule 2 has no to. Add to = \"<the same folder on the Media Share>\".");
    EXPECT_ERROR(r, "path_map[3].to", "[[path_map]] rule 3 to \"relative/x\" must be an absolute path, such as \"/var/mnt/nas/tv\".");
    EXPECT_ERROR(r, "path_map[4].source", "[[path_map]] rule 4 source \"plex\" must be \"sonarr\" or \"radarr\"; leave it out to apply the rule to both.");
    test_env_free(env);
}

/* ---- Windows paths ------------------------------------------------------------ */
/*
 * A Windows host (the fake fs in the windows style): home is C:\Users\ann
 * and config.toml is in %APPDATA%\bigscreen. Drive and UNC paths are
 * files under root/drives (fake_fs_windows). TOML literal strings ('...')
 * keep the backslashes as written.
 */

#define WIN_HOME "C:/Users/ann"
#define WIN_CONFIG WIN_HOME "/AppData/Roaming/bigscreen/config.toml"
#define WIN_CONFIG_SHOWN "C:\\Users\\ann\\AppData\\Roaming\\bigscreen\\config.toml"
#define WIN_ACCOUNT "PC\\ann"
#define SONARR_URL "[sonarr]\nurl = \"http://nas:8989\"\n"
#define RADARR_URL "[radarr]\nurl = \"http://nas:7878\"\n"

static const bs_config_result *load_windows(test_env *env, const char *toml)
{
    fake_fs_windows(&env->fs, test_env_mkdir(env, "drives"));
    test_env_write(env, "drives/C/Users/ann/AppData/Roaming/bigscreen/config.toml", toml, 0600);
    bs_config_result_free(env->config_result);
    env->config_result = bs_config_load(&env->fs.port, WIN_HOME, WIN_ACCOUNT, WIN_CONFIG, false);
    return env->config_result;
}

/* The icacls fix names the file in backslashes and the real account, so it
 * works pasted as-is in cmd or PowerShell. */
static void test_windows_readable_config_warns_with_icacls(void)
{
    test_env *env = test_env_new();
    fake_fs_readable_by_others(&env->fs, WIN_CONFIG);
    const bs_config_result *r = load_windows(env, SOURCES);
    EXPECT_OK(r);
    EXPECT_DIAG(r, BS_WARNING, "",
                "The config file " WIN_CONFIG_SHOWN " is readable by other users, who can see your API keys. "
                "Run icacls \"" WIN_CONFIG_SHOWN "\" /inheritance:r /grant:r \"PC\\ann:F\".");
    test_env_free(env);
}

static void test_windows_readable_key_file_warns_with_icacls(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "drives/D/keys/sonarr.key", "a1b2c3d4e5f60718293a4b5c6d7e8f90\n", 0600);
    fake_fs_readable_by_others(&env->fs, "D:/keys/sonarr.key");
    const bs_config_result *r = load_windows(env,
        SONARR_URL "api_key_file = 'D:\\keys\\sonarr.key'\n"
        RADARR_URL "api_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    EXPECT_OK(r);
    CHECK_INT(bs_diags_count(&r->diags, BS_WARNING), 1);
    EXPECT_DIAG(r, BS_WARNING, "sonarr.api_key_file",
                "sonarr.api_key_file \"D:\\keys\\sonarr.key\" is readable by other users. "
                "Run icacls \"D:\\keys\\sonarr.key\" /inheritance:r /grant:r \"PC\\ann:F\".");
    test_env_free(env);
}

/* No account from the platform: cmd's variables stand in for it. */
static void test_windows_fix_without_an_account_uses_cmd_variables(void)
{
    test_env *env = test_env_new();
    load_windows(env, SOURCES);
    fake_fs_readable_by_others(&env->fs, WIN_CONFIG);
    bs_config_result *r = bs_config_load(&env->fs.port, WIN_HOME, NULL, WIN_CONFIG, false);
    EXPECT_DIAG(r, BS_WARNING, "", "/grant:r \"%USERDOMAIN%\\%USERNAME%:F\".");
    bs_config_result_free(r);
    test_env_free(env);
}

static void test_windows_drive_and_unc_paths_are_absolute(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "drives/D/keys/sonarr.key", "a1b2c3d4e5f60718293a4b5c6d7e8f90\n", 0600);
    test_env_write(env, "drives/UNC/Vault/Public/keys/radarr.key", "0f9e8d7c6b5a49382716f5e4d3c2b1a0\n", 0600);
    const bs_config_result *r = load_windows(env,
        SONARR_URL "api_key_file = 'D:\\keys\\sonarr.key'\n"
        RADARR_URL "api_key_file = '\\\\Vault\\Public\\keys\\radarr.key'\n"
        "[[path_map]]\nfrom = \"/data/tv\"\nto = 'D:\\Media\\TV'\n"
        "[[path_map]]\nfrom = 'C:\\Movies'\nto = '\\\\Vault\\Public\\Media'\n"
        "[[path_map]]\nfrom = \"/data/music\"\nto = \"E:/Music\"\n");
    EXPECT_OK(r);
    CHECK_INT(r->diags.count, 0);
    if (r->config) {
        CHECK_STR(r->config->sonarr.api_key, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
        CHECK_STR(r->config->sonarr.api_key_file, "D:/keys/sonarr.key");
        CHECK_STR(r->config->radarr.api_key, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
        CHECK_STR(r->config->radarr.api_key_file, "//Vault/Public/keys/radarr.key");
        CHECK_INT(r->config->path_map_count, 3);
        CHECK_STR(r->config->path_map[0].to, "D:/Media/TV");
        CHECK_STR(r->config->path_map[1].from, "C:\\Movies"); /* as the Source spells it */
        CHECK_STR(r->config->path_map[1].to, "//Vault/Public/Media");
        CHECK_STR(r->config->path_map[2].to, "E:/Music");
    }
    test_env_free(env);
}

static void test_windows_home_and_relative_key_files(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "drives/C/Users/ann/bigscreen/key.txt", "a1b2c3d4e5f60718293a4b5c6d7e8f90", 0600);
    test_env_write(env, "drives/C/Users/ann/AppData/Roaming/bigscreen/keys/radarr.key", "0f9e8d7c6b5a49382716f5e4d3c2b1a0", 0600);
    const bs_config_result *r = load_windows(env,
        SONARR_URL "api_key_file = '~\\bigscreen\\key.txt'\n"
        RADARR_URL "api_key_file = 'keys\\radarr.key'\n");
    EXPECT_OK(r);
    if (r->config) {
        CHECK_STR(r->config->sonarr.api_key, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
        CHECK_STR(r->config->sonarr.api_key_file, WIN_HOME "/bigscreen/key.txt");
        CHECK_STR(r->config->radarr.api_key, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
        CHECK_STR(r->config->radarr.api_key_file, WIN_HOME "/AppData/Roaming/bigscreen/keys/radarr.key");
    }
    test_env_free(env);

    env = test_env_new();
    test_env_write(env, "drives/C/Users/ann/bigscreen/key.txt", "a1b2c3d4e5f60718293a4b5c6d7e8f90", 0600);
    r = load_windows(env, SONARR_URL "api_key_file = \"~/bigscreen/key.txt\"\n" RADARR_URL "api_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    EXPECT_OK(r);
    if (r->config)
        CHECK_STR(r->config->sonarr.api_key_file, WIN_HOME "/bigscreen/key.txt");
    test_env_free(env);
}

static void test_windows_rootless_and_drive_relative_paths_are_rejected(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load_windows(env,
        SONARR_URL "api_key_file = '\\keys\\sonarr.key'\n"
        RADARR_URL "api_key_file = 'C:radarr.key'\n"
        "[[path_map]]\nfrom = \"/data/a\"\nto = '\\Media'\n"
        "[[path_map]]\nfrom = \"/data/b\"\nto = 'D:Media\\TV'\n"
        "[[path_map]]\nfrom = \"/data/c\"\nto = '\\\\Vault'\n"
        "[[path_map]]\nfrom = \"/data/d\"\nto = 'Media\\TV'\n");
    EXPECT_ERROR(r, "sonarr.api_key_file",
                 "sonarr.api_key_file \"\\keys\\sonarr.key\" starts with \\ but has no drive letter. "
                 "Write it in full, such as \"C:\\keys\\sonarr.key\".");
    EXPECT_ERROR(r, "radarr.api_key_file",
                 "radarr.api_key_file \"C:radarr.key\" has a drive letter but no \\ after it. "
                 "Write it in full, such as \"C:\\radarr.key\".");
    EXPECT_ERROR(r, "path_map[1].to",
                 "[[path_map]] rule 1 to \"\\Media\" starts with \\ but has no drive letter. "
                 "Write it in full, such as \"C:\\Media\".");
    EXPECT_ERROR(r, "path_map[2].to",
                 "[[path_map]] rule 2 to \"D:Media\\TV\" has a drive letter but no \\ after it. "
                 "Write it in full, such as \"D:\\Media\\TV\".");
    EXPECT_ERROR(r, "path_map[3].to",
                 "[[path_map]] rule 3 to \"\\\\Vault\" names a server but no share. "
                 "Write it as \"\\\\server\\share\\folder\".");
    EXPECT_ERROR(r, "path_map[4].to",
                 "[[path_map]] rule 4 to \"Media\\TV\" must be an absolute path, such as \"D:\\TV\" or "
                 "\"\\\\nas\\media\\tv\".");
    test_env_free(env);
}

static void test_windows_key_file_errors_show_backslashes(void)
{
    test_env *env = test_env_new();
    test_env_mkdir(env, "drives/D/keys");
    const bs_config_result *r = load_windows(env,
        SONARR_URL "api_key_file = 'D:\\keys\\missing.key'\n" RADARR_URL "api_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    EXPECT_ERROR(r, "sonarr.api_key_file",
                 "sonarr.api_key_file \"D:\\keys\\missing.key\" can't be read (No such file or directory).");
    test_env_free(env);
}

/* On Linux a backslash is just a character in a name: nothing changes. */
static void test_posix_style_has_no_drive_letters(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env,
        SOURCES "[[path_map]]\nfrom = \"/data/a\"\nto = 'D:\\Media'\n"
                "[[path_map]]\nfrom = \"/data/b\"\nto = '\\Media'\n");
    EXPECT_ERROR(r, "path_map[1].to",
                 "[[path_map]] rule 1 to \"D:\\Media\" must be an absolute path, such as \"/var/mnt/nas/tv\".");
    EXPECT_ERROR(r, "path_map[2].to",
                 "[[path_map]] rule 2 to \"\\Media\" must be an absolute path, such as \"/var/mnt/nas/tv\".");
    test_env_free(env);

    /* "~\" is a name next to the config, not home. The error names the
     * path it resolved to. (No file is written there: a Windows host can't
     * have a backslash in a file name.) */
    env = test_env_new();
    r = load(env, "[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = '~\\key.txt'\n"
                  "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n");
    char *want = bs_xasprintf("sonarr.api_key_file \"%s/config/bigscreen/~\\key.txt\" can't be read (", env->root);
    EXPECT_ERROR(r, "sonarr.api_key_file", want);
    free(want);
    test_env_free(env);
}

static void test_path_map_duplicate_from_is_an_error(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env,
        SOURCES
        "[[path_map]]\nfrom = \"/data\"\nto = \"/a\"\n"
        "[[path_map]]\nfrom = \"/data/\"\nto = \"/b\"\nsource = \"radarr\"\n");
    EXPECT_ERROR(r, "path_map[2].from", "[[path_map]] rules 1 and 2 both map \"/data\" for Radarr. Remove one of them.");
    test_env_free(env);
}

static void test_path_map_same_from_for_different_sources_is_fine(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env,
        SOURCES
        "[[path_map]]\nfrom = \"/data\"\nto = \"/a\"\nsource = \"sonarr\"\n"
        "[[path_map]]\nfrom = \"/data\"\nto = \"/b\"\nsource = \"radarr\"\n");
    EXPECT_OK(r);
    test_env_free(env);
}

static void test_path_map_must_be_an_array_of_tables(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "path_map = \"/data\"\n" SOURCES);
    EXPECT_ERROR(r, "path_map", "path_map must be a list of [[path_map]] rules, each with from and to.");
    test_env_free(env);
}

/* ---- [keys] (parsed only) --------------------------------------------------- */

static void test_keys_must_be_lists_of_names(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[keys]\nselect = \"Return\"\n");
    EXPECT_ERROR(r, "keys.select", "keys.select must be a list of key names, such as select = [\"Return\", \"KP_Enter\"].");
    test_env_free(env);
}

/* ---- Syntax ------------------------------------------------------------------ */

static void test_toml_syntax_error_names_the_file(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "[sonarr\nurl = 1\n");
    CHECK(r->config == NULL);
    const bs_diag *d = find_diag(r, BS_ERROR, "");
    CHECK(d != NULL);
    if (d) {
        CHECK_CONTAINS(d->message, env->config_path);
        CHECK_CONTAINS(d->message, "isn't valid TOML");
        CHECK_NOT_CONTAINS(d->message, "(line"); /* the report appends the line once */
        CHECK_INT(d->line, 1);
    }
    test_env_free(env);
}

static void test_missing_config_file_is_an_error(void)
{
    test_env *env = test_env_new();
    char *path = bs_path_join(BS_PATH_POSIX, env->root, "absent.toml");
    bs_config_result *r = bs_config_load(&env->fs.port, NULL, NULL, path, false);
    CHECK(r->config == NULL);
    EXPECT_DIAG(r, BS_ERROR, "", "can't be read (No such file or directory)");
    bs_config_result_free(r);
    free(path);
    test_env_free(env);
}

/* ---- Code review batch 2, group 2 (CF-1 .. CF-17) ------------------------------ */

#define KEY_S "a1b2c3d4e5f60718293a4b5c6d7e8f90"
#define KEY_R "0f9e8d7c6b5a49382716f5e4d3c2b1a0"
/* A made-up key for the "never echoed" checks. */
#define SECRET "deadbeefdeadbeefdeadbeefdeadbeef"
#define RADARR_OK "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"" KEY_R "\"\n"

/* Writes `len` raw bytes (NULs and all) to root/relpath; returns its path (free it). */
static char *write_bytes(test_env *env, const char *relpath, const char *data, size_t len)
{
    char *path = bs_path_join(BS_PATH_POSIX, env->root, relpath);
    test_env_mkdir(env, "keys");
    const bs_fs_port *real = harness_os_real_fs();
    CHECK(real->create_file(real->self, path, data, len, 0600) == 0);
    return path;
}

static const bs_config_result *load_with_key_file(test_env *env, const char *data, size_t len)
{
    char *path = write_bytes(env, "keys/sonarr.key", data, len);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"%s\"\n" RADARR_OK, path);
    const bs_config_result *r = load(env, toml);
    free(toml);
    free(path);
    return r;
}

static void test_cf5_utf8_bom_is_stripped_from_a_key_file(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load_with_key_file(env, "\xEF\xBB\xBF" KEY_S "\r\n", 3 + 32 + 2);
    EXPECT_OK(r);
    CHECK_INT(r->diags.count, 0);
    if (r->config)
        CHECK_STR(r->config->sonarr.api_key, KEY_S);
    test_env_free(env);
}

static void test_cf5_utf16_key_file_says_to_save_plain_text(void)
{
    test_env *env = test_env_new();
    /* What PowerShell 5.1's "echo KEY > file" writes: BOM, then 16-bit characters. */
    const bs_config_result *r = load_with_key_file(env, "\xFF\xFE" "a\0b\0c\0\r\0\n\0", 12);
    EXPECT_ERROR(r, "sonarr.api_key_file", "Save it as plain text (UTF-8)");
    test_env_free(env);
    env = test_env_new();
    r = load_with_key_file(env, "ab\0cd", 5); /* a NUL with no BOM */
    EXPECT_ERROR(r, "sonarr.api_key_file", "Save it as plain text (UTF-8)");
    test_env_free(env);
}

static void test_cf5_key_with_whitespace_or_control_characters_is_rejected(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load_with_key_file(env, SECRET "\nsecond line\n", 32 + 13);
    EXPECT_ERROR(r, "sonarr.api_key_file", "holds spaces, line breaks or control characters");
    for (size_t i = 0; i < r->diags.count; i++)
        CHECK_NOT_CONTAINS(r->diags.items[i].message, SECRET);
    test_env_free(env);

    env = test_env_new();
    r = load(env, "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"a\\r\\nX: y\"\n" RADARR_OK);
    EXPECT_ERROR(r, "sonarr.api_key", "holds spaces, line breaks or control characters");
    test_env_free(env);

    env = test_env_new();
    r = load(env, "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"   \"\n" RADARR_OK);
    EXPECT_ERROR(r, "sonarr.api_key", "sonarr.api_key is empty");
    test_env_free(env);
}

static void test_cf5_a_key_that_is_not_32_hex_characters_warns(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"too-short\"\n" RADARR_OK);
    EXPECT_OK(r);
    EXPECT_DIAG(r, BS_WARNING, "sonarr.api_key", "isn't 32 hexadecimal characters");
    CHECK_INT(r->diags.count, 1);
    for (size_t i = 0; i < r->diags.count; i++)
        CHECK_NOT_CONTAINS(r->diags.items[i].message, "too-short");
    test_env_free(env);
}

static void test_cf6_top_level_setting_under_mpv_or_keys_is_not_passed_on(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[mpv]\nlog_level = \"debug\"\nvf = \"x\"\n[keys]\nwatched_threshold = 80\n");
    EXPECT_OK(r);
    EXPECT_DIAG(r, BS_WARNING, "mpv.log_level",
                "mpv.log_level is ignored: log_level is a top-level setting, so move it above the first [section].");
    EXPECT_DIAG(r, BS_WARNING, "keys.watched_threshold",
                "keys.watched_threshold is ignored: watched_threshold is a top-level setting, so move it above the first [section].");
    if (r->config) {
        CHECK_INT(r->config->mpv_count, 1);
        CHECK_STR(r->config->mpv[0].name, "vf");
        CHECK_INT(r->config->key_count, 0);
    }
    test_env_free(env);
}

static void test_cf7_cf9_url_must_be_an_address(void)
{
    static const struct {
        const char *url, *fix;
    } bad[] = {
        {"http://", "has no host name"},
        {"https://:8989", "has no host name"},
        {"http://user:pw@/x", "has no host name"},
        {"http://nas:8989 ", "spaces or control characters"},
        {"http://nas:8989/\\t", "spaces or control characters"},
        {"http://nas:8989/?apikey=" SECRET, "no ? query or # fragment"},
        {"http://nas:8989/#frag", "no ? query or # fragment"},
        {SECRET, "looks like an API key"},
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        test_env *env = test_env_new();
        char *toml = bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"" KEY_S "\"\n" RADARR_OK, bad[i].url);
        const bs_config_result *r = load(env, toml);
        CHECK_AT(r->config == NULL, __FILE__, __LINE__, "\"%s\" was accepted", bad[i].url);
        EXPECT_DIAG(r, BS_ERROR, "sonarr.url", bad[i].fix);
        free(toml);
        test_env_free(env);
    }
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "[sonarr]\nurl = \"http://user:pw@nas:8989/sonarr/\"\napi_key = \"" KEY_S "\"\n" RADARR_OK);
    EXPECT_OK(r);
    if (r->config)
        CHECK_STR(r->config->sonarr.url, "http://user:pw@nas:8989/sonarr");
    test_env_free(env);
}

static void test_cf7_no_diagnostic_for_a_bad_config_holds_the_key(void)
{
    /* Every way the key can land in the wrong place or a bad value. */
    const char *configs[] = {
        "[sonarr]\nurl = \"" SECRET "\"\napi_key = \"" KEY_S "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"" SECRET "@nas:8989\"\napi_key = \"" KEY_S "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"user:" SECRET "@nas:8989\"\napi_key = \"" KEY_S "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989/?apikey=" SECRET "\"\napi_key = \"" KEY_S "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989/#" SECRET "\"\napi_key = \"" KEY_S "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://user:" SECRET "@ /x\"\napi_key = \"" KEY_S "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://user:" SECRET "@\"\napi_key = \"" KEY_S "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"" SECRET "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"" SECRET "\"\napi_key = \"" SECRET "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"" SECRET " " SECRET "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"" SECRET "\\n" SECRET "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"" SECRET "\"\nlog_level = \"" SECRET "\"\n" RADARR_OK,
        "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"" SECRET "\"\nmissing_grace = \"" SECRET "\"\n" RADARR_OK,
        "[sonarr]\nurl = 5\napi_key = \"" SECRET "\"\n" RADARR_OK,
    };
    for (size_t i = 0; i < sizeof configs / sizeof *configs; i++) {
        test_env *env = test_env_new();
        const bs_config_result *r = load(env, configs[i]);
        CHECK_AT(r->diags.count > 0, __FILE__, __LINE__, "config %zu gave no diagnostic", i);
        for (size_t d = 0; d < r->diags.count; d++)
            CHECK_AT(!strstr(r->diags.items[d].message, SECRET), __FILE__, __LINE__, "config %zu: [%s] %s", i,
                     r->diags.items[d].key, r->diags.items[d].message);
        test_env_free(env);
    }
    /* A key file holding the key twice, and one with a path of its own. */
    test_env *env = test_env_new();
    const bs_config_result *r = load_with_key_file(env, SECRET " " SECRET, 65);
    CHECK(r->config == NULL);
    for (size_t d = 0; d < r->diags.count; d++)
        CHECK_NOT_CONTAINS(r->diags.items[d].message, SECRET);
    test_env_free(env);
}

static void test_cf8_nan_threshold_fails_the_range_check(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, "watched_threshold = nan\n" SOURCES);
    EXPECT_ERROR(r, "watched_threshold", "must be between 50 and 100");
    test_env_free(env);
    env = test_env_new();
    r = load(env, "watched_threshold = -nan\n" SOURCES);
    EXPECT_ERROR(r, "watched_threshold", "must be between 50 and 100");
    test_env_free(env);
}

static void test_cf10_path_map_from_must_be_rooted_and_duplicates_use_the_matchers_comparison(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[[path_map]]\nfrom = \"data/tv\"\nto = \"/mnt/tv\"\n");
    EXPECT_ERROR(r, "path_map[1].from", "must start at the root");
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[[path_map]]\nfrom = 'D:\\TV'\nto = \"/mnt/a\"\n[[path_map]]\nfrom = 'd:\\tv\\'\nto = \"/mnt/b\"\n");
    EXPECT_ERROR(r, "path_map[2].from", "rules 1 and 2 both map");
    test_env_free(env);

    env = test_env_new();
    r = load(env, SOURCES "[[path_map]]\nfrom = \"/data//tv\"\nto = \"/mnt/a\"\n[[path_map]]\nfrom = \"/data/tv/\"\nto = \"/mnt/b\"\n");
    EXPECT_ERROR(r, "path_map[2].from", "rules 1 and 2 both map");
    test_env_free(env);

    /* Case differs, but a POSIX from is case-sensitive: two different folders. */
    env = test_env_new();
    r = load(env, SOURCES "[[path_map]]\nfrom = \"/data/TV\"\nto = \"/mnt/a\"\n[[path_map]]\nfrom = \"/data/tv\"\nto = \"/mnt/b\"\n");
    EXPECT_OK(r);
    test_env_free(env);
}

static void test_cf12_tilde_needs_a_home_folder(void)
{
    test_env *env = test_env_new();
    test_env_write(env, "home/keys/sonarr", KEY_S, 0600);
    char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"~/keys/sonarr\"\n" RADARR_OK);
    test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
    bs_config_result *r = bs_config_load(&env->fs.port, NULL, NULL, env->config_path, false);
    CHECK(r->config == NULL);
    EXPECT_DIAG(r, BS_ERROR, "sonarr.api_key_file", "starts with ~ but bigscreen doesn't know your home folder");
    bs_config_result_free(r);

    char *home = bs_path_join(BS_PATH_POSIX, env->root, "home");
    r = bs_config_load(&env->fs.port, home, NULL, env->config_path, false);
    EXPECT_OK(r);
    if (r->config)
        CHECK_STR(r->config->sonarr.api_key, KEY_S);
    bs_config_result_free(r);
    free(home);
    free(toml);
    test_env_free(env);
}

static void test_cf13_mpv_floats_keep_their_precision(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load(env, SOURCES "[mpv]\nsub-delay = 0.1234567\ndemuxer-max-bytes = 1500000000.0\n"
                                                  "tiny = 0.5\nthird = 0.1\nbig = 123456789.125\n");
    EXPECT_OK(r);
    if (r->config && r->config->mpv_count == 5) {
        CHECK_STR(r->config->mpv[0].value, "0.1234567");
        CHECK_STR(r->config->mpv[1].value, "1500000000");
        CHECK_STR(r->config->mpv[2].value, "0.5");
        CHECK_STR(r->config->mpv[3].value, "0.1");
        CHECK_STR(r->config->mpv[4].value, "123456789.125");
    } else if (r->config) {
        CHECK_INT(r->config->mpv_count, 5);
    }
    test_env_free(env);
}

/* In the Flatpak only ~/.config/bigscreen is visible (ADR 0006), so a key
 * file elsewhere reads as missing: the error says why and what to do. A
 * file missing inside the config folder, or outside the sandbox, keeps the
 * plain advice. */
static void test_flatpak_key_file_outside_the_config_folder_says_the_sandbox_hides_it(void)
{
    test_env *env = test_env_new();
    const char *cases[][2] = {
        {"/home/ann/keys/sonarr", "1"},
        {"../keys/sonarr", "1"},
        {"keys/sonarr", "0"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        for (int flatpak = 0; flatpak <= 1; flatpak++) {
            char *toml = bs_xasprintf("[sonarr]\nurl = \"http://nas:8989\"\napi_key_file = \"%s\"\n" RADARR_OK,
                                      cases[i][0]);
            test_env_write(env, "config/bigscreen/config.toml", toml, 0600);
            bs_config_result *r = bs_config_load(&env->fs.port, NULL, NULL, env->config_path, flatpak);
            CHECK(r->config == NULL);
            const bs_diag *d = find_diag(r, BS_ERROR, "sonarr.api_key_file");
            CHECK(d != NULL);
            if (d) {
                CHECK_CONTAINS(d->message, "can't be read");
                if (flatpak && cases[i][1][0] == '1') {
                    CHECK_CONTAINS(d->message, "The Flatpak sees only files inside ~/.config/bigscreen");
                    CHECK_CONTAINS(d->message, "set sonarr.api_key_file to its name");
                } else {
                    CHECK_NOT_CONTAINS(d->message, "Flatpak");
                    CHECK_CONTAINS(d->message, "Check the path and its permissions.");
                }
            }
            bs_config_result_free(r);
            free(toml);
        }
    test_env_free(env);
}

static void test_cf17_utf16_config_says_to_save_as_utf8_and_a_syntax_error_has_one_line(void)
{
    test_env *env = test_env_new();
    char *path = write_bytes(env, "keys/utf16.toml", "\xFF\xFE[\0s\0o\0n\0", 8);
    bs_config_result *r = bs_config_load(&env->fs.port, NULL, NULL, path, false);
    CHECK(r->config == NULL);
    EXPECT_DIAG(r, BS_ERROR, "", "Save it as UTF-8");
    const bs_diag *d = find_diag(r, BS_ERROR, "");
    if (d) {
        CHECK_NOT_CONTAINS(d->message, "invalid UTF8");
        /* No line number: not "(line N)" in the text, and none attached.
         * (The message holds the config's path, which may contain "line".) */
        CHECK_NOT_CONTAINS(d->message, "(line");
        CHECK_INT(d->line, 0);
    }
    bs_config_result_free(r);
    free(path);
    test_env_free(env);

    env = test_env_new();
    r = (bs_config_result *)load(env, "[sonarr\nurl = 1\n");
    d = find_diag(r, BS_ERROR, "");
    CHECK(d != NULL);
    if (d) {
        CHECK_NOT_CONTAINS(d->message, "(line"); /* the report appends "(line N)" once, from d->line */
        CHECK_INT(d->line, 1);
    }
    test_env_free(env);
}

/* ---- Template --------------------------------------------------------------- */

/* The template under a path style: loaded through a windows fs for the
 * windows one. */
static const bs_config_result *load_template(test_env *env, bs_path_style style, const char *tpl)
{
    return style == BS_PATH_WINDOWS ? load_windows(env, tpl) : load(env, tpl);
}

static void template_needs_only_the_required_keys(bs_path_style style)
{
    test_env *env = test_env_new();
    const bs_config_result *r = load_template(env, style, bs_config_template(style));
    CHECK(r->config == NULL);
    CHECK_INT(bs_diags_count(&r->diags, BS_WARNING), 0);
    EXPECT_DIAG(r, BS_ERROR, "sonarr.url", "sonarr.url is missing");
    EXPECT_DIAG(r, BS_ERROR, "sonarr.api_key", "sonarr.api_key is missing");
    EXPECT_DIAG(r, BS_ERROR, "radarr.url", "radarr.url is missing");
    EXPECT_DIAG(r, BS_ERROR, "radarr.api_key", "radarr.api_key is missing");
    CHECK_INT(bs_diags_count(&r->diags, BS_ERROR), 4);
    test_env_free(env);
}

static void test_template_needs_only_the_required_keys(void)
{
    template_needs_only_the_required_keys(BS_PATH_POSIX);
    template_needs_only_the_required_keys(BS_PATH_WINDOWS);
}

/* `text` with the first `from` replaced by `to` (a copy; `from` must be there). */
static char *replace_once(char *text, const char *from, const char *to)
{
    const char *at = strstr(text, from);
    CHECK_AT(at != NULL, __FILE__, __LINE__, "the template has no \"%s\"", from);
    if (!at)
        return text;
    char *out = bs_xasprintf("%.*s%s%s", (int)(at - text), text, to, at + strlen(from));
    free(text);
    return out;
}

/* Uncommenting every "# key = value" line of the template must give a
 * valid config with no warnings: the template documents real keys with
 * their real defaults. */
static void template_documents_real_keys_and_defaults(bs_path_style style)
{
    const char *tpl = bs_config_template(style);
    char *out = bs_xmalloc(strlen(tpl) + 1);
    char *o = out;
    for (const char *line = tpl; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line + 1) : strlen(line);
        /* "#key = ..." and "#[section]" lines are commented-out settings;
         * "# text" lines are prose. */
        if (line[0] == '#' && line[1] != ' ' && line[1] != '#' && line[1] != '\n') {
            memcpy(o, line + 1, len - 1);
            o += len - 1;
        } else {
            memcpy(o, line, len);
            o += len;
        }
        line += len;
    }
    *o = '\0';
    out = replace_once(out, "paste-your-sonarr-api-key-here", "a1b2c3d4e5f60718293a4b5c6d7e8f90");
    out = replace_once(out, "paste-your-radarr-api-key-here", "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    test_env *env = test_env_new();
    const bs_config_result *r = load_template(env, style, out);
    EXPECT_OK(r);
    CHECK_INT(r->diags.count, 0);
    if (r->diags.count)
        dump(r);
    if (r->config) {
        CHECK(r->config->watched_threshold == 90.0);
        CHECK_INT(r->config->quick_check_interval_ms, 15LL * 60 * 1000);
        CHECK_INT(r->config->playback.relock_delay_film_ms, 5500);
        CHECK_INT(r->config->playback.cache_mb, 500);
        CHECK(is_default_accent(r->config->ui.accent));
        CHECK(r->config->path_map_count >= 1);
        if (r->config->path_map_count)
            CHECK_STR(r->config->path_map[0].to, style == BS_PATH_WINDOWS ? "Z:/TV" : "/var/mnt/nas/tv");
    }
    free(out);
    test_env_free(env);
}

static void test_template_documents_real_keys_and_defaults(void)
{
    template_documents_real_keys_and_defaults(BS_PATH_POSIX);
    template_documents_real_keys_and_defaults(BS_PATH_WINDOWS);
}

/* The prose names this OS's folders and commands, not the other's. */
static void test_template_prose_follows_the_path_style(void)
{
    const char *posix = bs_config_template(BS_PATH_POSIX);
    CHECK_CONTAINS(posix, "chmod 600");
    CHECK_CONTAINS(posix, "$XDG_STATE_HOME/bigscreen");
    CHECK_CONTAINS(posix, "--share-root /var/mnt");
    const char *win = bs_config_template(BS_PATH_WINDOWS);
    CHECK_CONTAINS(win, "%LOCALAPPDATA%\\bigscreen");
    CHECK_CONTAINS(win, "#to = 'Z:\\TV'");
    CHECK(strstr(win, "chmod") == NULL);
    CHECK(strstr(win, "XDG") == NULL);
    CHECK(strstr(win, "/var/mnt") == NULL);
}

/* ---- Coverage pass (2026-11-12) ------------------------------------------------ */

/* Tickets 49/50: the template's [playback], [ui] and [keys] headers are
 * real, so uncommenting one setting under each (with a value of one's
 * own) lands it in its own table: no warning, and the value applies. The
 * Keys prose names show_help (ticket 36). */
static void template_tables_take_an_uncommented_setting(bs_path_style style)
{
    char *t = bs_xstrdup(bs_config_template(style));
    CHECK_CONTAINS(t, " show_help\n");
    t = replace_once(t, "#url = \"http://nas:8989\"", "url = \"http://nas:8989\"");
    t = replace_once(t, "#api_key = \"paste-your-sonarr-api-key-here\"", "api_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"");
    t = replace_once(t, "#url = \"http://nas:7878\"", "url = \"http://nas:7878\"");
    t = replace_once(t, "#api_key = \"paste-your-radarr-api-key-here\"", "api_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"");
    t = replace_once(t, "#audio_languages = []", "audio_languages = [\"ja\"]");
    t = replace_once(t, "#accent = \"#FFBD5C\"", "accent = \"#3CC8C8\"");
    t = replace_once(t, "#select = [\"Return\", \"KP_Enter\"]", "select = [\"Return\"]");
    test_env *env = test_env_new();
    const bs_config_result *r = load_template(env, style, t);
    EXPECT_OK(r);
    CHECK_INT(r->diags.count, 0);
    if (r->diags.count)
        dump(r);
    if (r->config) {
        const bs_config *c = r->config;
        CHECK_INT(c->playback.audio_languages.count, 1);
        if (c->playback.audio_languages.count)
            CHECK_STR(c->playback.audio_languages.items[0], "ja");
        CHECK(c->ui.accent.r == 60 / 255.0f && c->ui.accent.g == 200 / 255.0f && c->ui.accent.b == 200 / 255.0f);
        CHECK_INT(c->key_count, 1);
        if (c->key_count) {
            CHECK_STR(c->keys[0].action, "select");
            CHECK_INT(c->keys[0].key_count, 1);
        }
    }
    free(t);
    test_env_free(env);
}

static void test_template_tables_take_an_uncommented_setting(void)
{
    template_tables_take_an_uncommented_setting(BS_PATH_POSIX);
    template_tables_take_an_uncommented_setting(BS_PATH_WINDOWS);
}

int main(void)
{
    RUN(test_minimal_config_is_fully_defaulted);
    RUN(test_trailing_slash_is_dropped_from_urls);
    RUN(test_every_key_can_be_set);
    RUN(test_missing_sections_are_errors);
    RUN(test_missing_url_and_key_are_errors);
    RUN(test_url_must_be_http);
    RUN(test_api_key_and_key_file_together_is_an_error);
    RUN(test_api_key_file_is_read_and_trimmed);
    RUN(test_relative_api_key_file_is_next_to_the_config);
    RUN(test_unreadable_or_empty_api_key_file_is_an_error);
    RUN(test_api_key_file_denied_by_the_fs_is_an_error);
    RUN(test_readable_config_warns_but_loads);
    RUN(test_readable_key_file_warns);
    RUN(test_private_files_do_not_warn);
    RUN(test_unknown_keys_warn_and_do_not_fail);
    RUN(test_unknown_key_in_source_section_warns);
    RUN(test_top_level_key_inside_a_section_says_to_move_it);
    RUN(test_watched_threshold_range);
    RUN(test_wrong_types_name_the_expected_type);
    RUN(test_wrong_type_reports_the_line);
    RUN(test_durations_need_units);
    RUN(test_duration_units);
    RUN(test_duration_ranges);
    RUN(test_duration_edges_are_allowed);
    RUN(test_log_level_values);
    RUN(test_log_section_points_at_log_level);
    RUN(test_still_watching_range);
    RUN(test_cache_mb_range_and_type);
    RUN(test_ui_fullscreen);
    RUN(test_accent_spellings);
    RUN(test_bad_accent_warns_and_keeps_the_default);
    RUN(test_empty_language_code_is_an_error);
    RUN(test_mpv_values_must_be_scalars);
    RUN(test_mpv_must_be_a_table);
    RUN(test_path_map_rule_errors);
    RUN(test_windows_readable_config_warns_with_icacls);
    RUN(test_windows_readable_key_file_warns_with_icacls);
    RUN(test_windows_fix_without_an_account_uses_cmd_variables);
    RUN(test_windows_drive_and_unc_paths_are_absolute);
    RUN(test_windows_home_and_relative_key_files);
    RUN(test_windows_rootless_and_drive_relative_paths_are_rejected);
    RUN(test_windows_key_file_errors_show_backslashes);
    RUN(test_posix_style_has_no_drive_letters);
    RUN(test_path_map_duplicate_from_is_an_error);
    RUN(test_path_map_same_from_for_different_sources_is_fine);
    RUN(test_path_map_must_be_an_array_of_tables);
    RUN(test_keys_must_be_lists_of_names);
    RUN(test_toml_syntax_error_names_the_file);
    RUN(test_missing_config_file_is_an_error);
    RUN(test_template_needs_only_the_required_keys);
    RUN(test_template_documents_real_keys_and_defaults);
    RUN(test_template_prose_follows_the_path_style);
    RUN(test_template_tables_take_an_uncommented_setting);
    RUN(test_cf5_utf8_bom_is_stripped_from_a_key_file);
    RUN(test_cf5_utf16_key_file_says_to_save_plain_text);
    RUN(test_cf5_key_with_whitespace_or_control_characters_is_rejected);
    RUN(test_cf5_a_key_that_is_not_32_hex_characters_warns);
    RUN(test_cf6_top_level_setting_under_mpv_or_keys_is_not_passed_on);
    RUN(test_cf7_cf9_url_must_be_an_address);
    RUN(test_cf7_no_diagnostic_for_a_bad_config_holds_the_key);
    RUN(test_cf8_nan_threshold_fails_the_range_check);
    RUN(test_cf10_path_map_from_must_be_rooted_and_duplicates_use_the_matchers_comparison);
    RUN(test_cf12_tilde_needs_a_home_folder);
    RUN(test_flatpak_key_file_outside_the_config_folder_says_the_sandbox_hides_it);
    RUN(test_cf13_mpv_floats_keep_their_precision);
    RUN(test_cf17_utf16_config_says_to_save_as_utf8_and_a_syntax_error_has_one_line);
    RUN(test_ux8_suggested_keys_line_round_trips);
    return test_report();
}
