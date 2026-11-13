/* The track defaults with the shipped config (ticket 61). The Household's
 * rule: English audio when the file has it, else the file's default audio;
 * with audio that isn't English, English full subtitles when the file has
 * them; with English audio, subtitles off but forced English on. Each case
 * runs through the config loader under every shape the config takes: an
 * empty audio_languages, the key absent, [playback] commented out (the
 * Household's real config), and the generated template (POSIX and Windows)
 * with only the source keys filled in or with every setting uncommented.
 * Config text in, the Track Rules' choice (as playback_tracks.c builds its
 * preferences) out. */
#include <stdlib.h>

#include "../test.h"
#include "core/track_rules.h"
#include "harness.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

#define SOURCES                                                                            \
    "[sonarr]\nurl = \"http://nas:8989\"\napi_key = \"a1b2c3d4e5f60718293a4b5c6d7e8f90\"\n"                         \
    "[radarr]\nurl = \"http://nas:7878\"\napi_key = \"0f9e8d7c6b5a49382716f5e4d3c2b1a0\"\n"

/* The [playback] part of the Household's real config (2026-11-11): the
 * header and every key commented out. */
#define REAL_PLAYBACK                                                                      \
    "# ---- Playback --------------------------------------------------------------\n"     \
    "\n"                                                                                   \
    "#[playback]\n"                                                                        \
    "# Play the next Episode of a Season when one ends.\n"                                 \
    "#auto_play = true\n"                                                                  \
    "# Preferred audio languages, in order, such as [\"en\", \"ja\"]. Empty uses\n"        \
    "# the file's default track.\n"                                                        \
    "#audio_languages = []\n"                                                              \
    "# The Household's subtitle languages: forced subtitles in these are always\n"         \
    "# on, and full ones come on when the audio is in another language.\n"                 \
    "#subtitle_languages = [\"en\"]\n"                                                     \
    "#refresh_rate_switching = true\n"

/* ---- The config shapes ----------------------------------------------------- */

/* The template with lines whose text after the "#" starts with one of
 * `keys` uncommented (NULL: every setting, as test_config.c does). */
static char *uncomment(const char *tpl, const char *const *keys, size_t nkeys)
{
    char *out = bs_xmalloc(strlen(tpl) + 1);
    char *o = out;
    for (const char *line = tpl; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line + 1) : strlen(line);
        bool setting = line[0] == '#' && line[1] != ' ' && line[1] != '#' && line[1] != '\n';
        bool take = setting && !keys;
        for (size_t k = 0; setting && keys && k < nkeys; k++)
            take |= strncmp(line + 1, keys[k], strlen(keys[k])) == 0;
        memcpy(o, line + take, len - take);
        o += len - take;
        line += len;
    }
    *o = '\0';
    return out;
}

/* The template's two placeholder keys, replaced by made-up 32 hex keys. */
static char *with_keys(char *t)
{
    static const char *const from[] = {"paste-your-sonarr-api-key-here", "paste-your-radarr-api-key-here"};
    static const char *const to[] = {"a1b2c3d4e5f60718293a4b5c6d7e8f90", "0f9e8d7c6b5a49382716f5e4d3c2b1a0"};
    for (size_t i = 0; i < 2; i++) {
        char *at = strstr(t, from[i]);
        if (!at)
            continue;
        char *out = bs_xasprintf("%.*s%s%s", (int)(at - t), t, to[i], at + strlen(from[i]));
        free(t);
        t = out;
    }
    return t;
}

static char *template_with_sources(bs_path_style style)
{
    static const char *const keys[] = {"url = ", "api_key = "};
    return with_keys(uncomment(bs_config_template(style), keys, N(keys)));
}

typedef struct shape {
    const char *name;
    char *toml;
    size_t warnings; /* expected */
} shape;

static size_t shapes(shape out[8])
{
    size_t n = 0;
    out[n++] = (shape){"audio_languages = []", bs_xstrdup(SOURCES "[playback]\naudio_languages = []\n"), 0};
    out[n++] = (shape){"no audio_languages key", bs_xstrdup(SOURCES "[playback]\nauto_play = true\n"), 0};
    out[n++] = (shape){"no [playback] at all", bs_xstrdup(SOURCES), 0};
    out[n++] = (shape){"#[playback], the real config", bs_xstrdup(SOURCES "\n" REAL_PLAYBACK), 0};
    /* A key uncommented under the commented header lands in [radarr]: a
     * warning, and the default stays. */
    out[n++] = (shape){"#[playback] with audio_languages = [] uncommented",
                       bs_xstrdup(SOURCES "#[playback]\naudio_languages = []\n"), 1};
    out[n++] = (shape){"template (POSIX), sources filled", template_with_sources(BS_PATH_POSIX), 0};
    out[n++] = (shape){"template (Windows), sources filled", template_with_sources(BS_PATH_WINDOWS), 0};
    /* Every setting uncommented: audio_languages = [] and subtitle_languages
     * = ["en"] written out. The [[path_map]] example needs its folder only
     * on the POSIX template here (the Windows one names Z:). */
    out[n++] = (shape){"template (POSIX), every setting uncommented", with_keys(uncomment(bs_config_template(BS_PATH_POSIX), NULL, 0)),
                       0};
    return n;
}

static void free_shapes(shape *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(s[i].toml);
}

/* As playback_tracks.c's prefs_of. */
static bs_track_prefs prefs_of(const bs_config *c)
{
    return (bs_track_prefs){
        .audio_languages = (const char *const *)c->playback.audio_languages.items,
        .audio_language_count = c->playback.audio_languages.count,
        .subtitle_languages = (const char *const *)c->playback.subtitle_languages.items,
        .subtitle_language_count = c->playback.subtitle_languages.count,
    };
}

/* Chooses for `tracks` under every shape and checks the audio and subtitle
 * ids (0 = subtitles off). */
static void expect_everywhere(const bs_player_track *tracks, size_t count, int64_t audio_id, int64_t subtitle_id,
                              const char *where)
{
    shape s[8];
    size_t n = shapes(s);
    for (size_t i = 0; i < n; i++) {
        test_env *env = test_env_new();
        const bs_config_result *r = test_env_load_config(env, s[i].toml);
        CHECK_AT(r->config != NULL, __FILE__, __LINE__, "%s: \"%s\" has errors", where, s[i].name);
        CHECK_AT(bs_diags_count(&r->diags, BS_WARNING) == s[i].warnings, __FILE__, __LINE__,
                 "%s: \"%s\" gave %zu warnings", where, s[i].name, bs_diags_count(&r->diags, BS_WARNING));
        if (r->config) {
            CHECK_INT(r->config->playback.audio_languages.count, 0);
            bs_track_prefs prefs = prefs_of(r->config);
            bs_track_choice c = bs_track_choose(tracks, count, &prefs, NULL);
            CHECK_AT(c.audio_id == audio_id, __FILE__, __LINE__, "%s: \"%s\" chose audio #%lld, not #%lld", where,
                     s[i].name, (long long)c.audio_id, (long long)audio_id);
            CHECK_AT(c.subtitle_id == subtitle_id, __FILE__, __LINE__, "%s: \"%s\" chose subtitles #%lld, not #%lld",
                     where, s[i].name, (long long)c.subtitle_id, (long long)subtitle_id);
        }
        test_env_free(env);
    }
    free_shapes(s, n);
}

/* ---- Tracks ------------------------------------------------------------------ */

static bs_player_track audio(int64_t id, const char *lang, bool is_default)
{
    return (bs_player_track){.id = id, .audio = true, .lang = lang, .codec = "ac3", .channels = 6,
                             .is_default = is_default};
}
static bs_player_track sub(int64_t id, const char *lang, const char *title)
{
    return (bs_player_track){.id = id, .audio = false, .lang = lang, .title = title, .codec = "subrip"};
}

/* ---- The rule ------------------------------------------------------------------ */

static void test_english_present_but_not_flagged_default_plays_with_subtitles_off(void)
{
    /* Italian flagged default, English second, English full subtitles in the file. */
    bs_player_track t[] = {audio(1, "ita", true), audio(2, "eng", false), audio(3, "fre", false),
                           sub(4, "eng", NULL), sub(5, "ita", NULL)};
    expect_everywhere(t, N(t), 2, 0, "English not default");
}

static void test_no_english_audio_plays_the_default_with_english_full_subtitles(void)
{
    /* Japanese flagged default; English SDH listed before English full. */
    bs_player_track t[] = {audio(1, "fre", false), audio(2, "jpn", true), sub(3, "eng", "SDH"),
                           sub(4, "eng", NULL), sub(5, "fre", NULL)};
    t[2].hearing_impaired = true;
    expect_everywhere(t, N(t), 2, 4, "no English audio");
}

static void test_no_english_audio_without_a_default_plays_the_first(void)
{
    bs_player_track t[] = {audio(1, "jpn", false), audio(2, "kor", false), sub(3, "eng", NULL)};
    expect_everywhere(t, N(t), 1, 3, "no English audio, no default");
}

static void test_no_english_audio_and_no_english_subtitles_plays_the_default_with_subtitles_off(void)
{
    bs_player_track t[] = {audio(1, "jpn", false), audio(2, "fre", true), sub(3, "fre", NULL), sub(4, "spa", NULL),
                           sub(5, "fre", "Forced")};
    t[4].forced = true;
    expect_everywhere(t, N(t), 2, 0, "no English at all");
}

static void test_english_audio_turns_on_forced_english_subtitles(void)
{
    bs_player_track t[] = {audio(1, "eng", true), audio(2, "spa", false), sub(3, "eng", NULL),
                           sub(4, "eng", "Forced"), sub(5, "eng", "SDH")};
    t[3].forced = true;
    t[4].hearing_impaired = true;
    expect_everywhere(t, N(t), 1, 4, "English with forced");
    /* Forced by title alone ("Foreign Parts Only"), and with English not the default. */
    bs_player_track u[] = {audio(1, "spa", true), audio(2, "eng", false), sub(3, "eng", NULL),
                           sub(4, "eng", "Foreign Parts Only")};
    expect_everywhere(u, N(u), 2, 4, "English not default, forced by title");
}

/* ---- Edge cases (ticket 61's decisions) ------------------------------------------ */

/* Several English tracks: the default-flagged English one, else the first;
 * never a commentary, even flagged default. */
static void test_several_english_tracks(void)
{
    bs_player_track t[] = {audio(1, "jpn", false), audio(2, "eng", false), audio(3, "eng", true)};
    t[1].channels = 2;
    expect_everywhere(t, N(t), 3, 0, "English, the default-flagged one");
    bs_player_track u[] = {audio(1, "jpn", true), audio(2, "eng", false), audio(3, "eng", false)};
    expect_everywhere(u, N(u), 2, 0, "English, none flagged: the first");
    bs_player_track v[] = {audio(1, "eng", true), audio(2, "eng", false), audio(3, "jpn", false)};
    v[0].title = "Commentary with the Director";
    expect_everywhere(v, N(v), 2, 0, "English commentary flagged default");
}

/* A commentary is never the audio, even as the only English track or the
 * file's default: then the foreign rule applies. */
static void test_commentary_tracks_are_never_the_default(void)
{
    bs_player_track t[] = {audio(1, "eng", true), audio(2, "jpn", false), sub(3, "eng", NULL)};
    t[0].title = "Director's Commentary";
    expect_everywhere(t, N(t), 2, 3, "only English is commentary");
}

/* "und" or untagged audio counts as English for the subtitles (the
 * Household's language), but isn't English for the audio: a real English
 * track wins over it; with none, the file's default plays. */
static void test_und_and_untagged_audio(void)
{
    bs_player_track t[] = {audio(1, "und", true), audio(2, "eng", false), sub(3, "eng", NULL)};
    expect_everywhere(t, N(t), 2, 0, "und default, English second");
    bs_player_track u[] = {audio(1, "und", true), audio(2, "jpn", false), sub(3, "eng", NULL)};
    expect_everywhere(u, N(u), 1, 0, "und default, no English");
    bs_player_track v[] = {audio(1, NULL, false), sub(2, "eng", NULL), sub(3, "eng", "Forced")};
    v[2].forced = true;
    expect_everywhere(v, N(v), 1, 3, "untagged audio, forced English on");
    bs_player_track w[] = {audio(1, "jpn", true), audio(2, "und", false), sub(3, "eng", NULL)};
    expect_everywhere(w, N(w), 1, 3, "Japanese default, und second");
}

/* Full English is preferred over SDH; SDH when it's the only English
 * subtitle; forced when that's all there is. */
static void test_sdh_versus_full_english_subtitles(void)
{
    bs_player_track t[] = {audio(1, "jpn", true), sub(2, "eng", "English SDH"), sub(3, "eng", "Forced"),
                           sub(4, "eng", NULL)};
    t[2].forced = true;
    expect_everywhere(t, N(t), 1, 4, "full over SDH");
    bs_player_track u[] = {audio(1, "jpn", true), sub(2, "eng", "Forced"), sub(3, "eng", "English SDH")};
    u[1].forced = true;
    expect_everywhere(u, N(u), 1, 3, "SDH over forced");
    bs_player_track v[] = {audio(1, "jpn", true), sub(2, "eng", "Forced")};
    v[1].forced = true;
    expect_everywhere(v, N(v), 1, 2, "only forced");
}

/* subtitle_languages = [] as well: no Household language at all. The
 * file's default audio, and subtitles off, forced ones too. */
static void test_empty_subtitle_languages_too(void)
{
    test_env *env = test_env_new();
    const bs_config_result *r =
        test_env_load_config(env, SOURCES "[playback]\naudio_languages = []\nsubtitle_languages = []\n");
    CHECK(r->config != NULL);
    CHECK_INT(r->diags.count, 0);
    if (r->config) {
        CHECK_INT(r->config->playback.subtitle_languages.count, 0);
        bs_track_prefs prefs = prefs_of(r->config);
        bs_player_track t[] = {audio(1, "jpn", true), audio(2, "eng", false), sub(3, "eng", NULL),
                               sub(4, "eng", "Forced")};
        t[3].forced = true;
        bs_track_choice c = bs_track_choose(t, N(t), &prefs, NULL);
        CHECK_INT(c.audio_id, 1);
        CHECK_INT(c.audio_by, BS_TRACK_BY_DEFAULT);
        CHECK_INT(c.subtitle_id, 0);
    }
    test_env_free(env);
}

/* The shapes themselves: each loads, with subtitle_languages ["en"]. */
static void test_every_shape_has_english_as_the_households_language(void)
{
    shape s[8];
    size_t n = shapes(s);
    CHECK_INT(n, 8);
    for (size_t i = 0; i < n; i++) {
        test_env *env = test_env_new();
        const bs_config_result *r = test_env_load_config(env, s[i].toml);
        CHECK_AT(r->config != NULL, __FILE__, __LINE__, "\"%s\" has errors", s[i].name);
        if (r->config) {
            CHECK_INT(r->config->playback.audio_languages.count, 0);
            CHECK_INT(r->config->playback.subtitle_languages.count, 1);
            if (r->config->playback.subtitle_languages.count == 1)
                CHECK_STR(r->config->playback.subtitle_languages.items[0], "en");
        }
        test_env_free(env);
    }
    free_shapes(s, n);
}

int main(void)
{
    RUN(test_every_shape_has_english_as_the_households_language);
    RUN(test_english_present_but_not_flagged_default_plays_with_subtitles_off);
    RUN(test_no_english_audio_plays_the_default_with_english_full_subtitles);
    RUN(test_no_english_audio_without_a_default_plays_the_first);
    RUN(test_no_english_audio_and_no_english_subtitles_plays_the_default_with_subtitles_off);
    RUN(test_english_audio_turns_on_forced_english_subtitles);
    RUN(test_several_english_tracks);
    RUN(test_commentary_tracks_are_never_the_default);
    RUN(test_und_and_untagged_audio);
    RUN(test_sdh_versus_full_english_subtitles);
    RUN(test_empty_subtitle_languages_too);
    return test_report();
}
