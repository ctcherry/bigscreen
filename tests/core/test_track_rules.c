/* Track Rules (ticket 13): the decision table of wayfinder 16 for audio and
 * subtitles row by row, remembered choices winning, language tags, and the
 * picker's entries and labels with look-alikes merged. Tickets 49 and 50:
 * empty audio_languages falling back to subtitle_languages, the subtitles
 * for a given audio, the reasons the log gives, and the Auto entry with its
 * label and the chosen mark. Pure: track lists and preferences in, choices
 * and labels out. */
#include <stdlib.h>

#include "../test.h"
#include "core/track_rules.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

static bs_player_track audio(int64_t id, const char *lang, const char *codec, int ch)
{
    return (bs_player_track){.id = id, .audio = true, .lang = lang, .codec = codec, .channels = ch};
}
static bs_player_track sub(int64_t id, const char *lang, const char *title)
{
    return (bs_player_track){.id = id, .audio = false, .lang = lang, .title = title, .codec = "subrip"};
}

static bs_track_choice choose(const bs_player_track *t, size_t n, const char *const *audio_langs, size_t na,
                              const char *const *sub_langs, size_t ns, const bs_track_memory *mem)
{
    bs_track_prefs prefs = {audio_langs, na, sub_langs, ns};
    return bs_track_choose(t, n, &prefs, mem);
}

static const char *const EN[] = {"en"};

static bs_track_choice plain(const bs_player_track *t, size_t n)
{
    return choose(t, n, NULL, 0, EN, 1, NULL);
}

/* ---- Audio ------------------------------------------------------------------------ */

/* With no language lists at all (ticket 49 puts subtitle_languages before the default). */
static void test_audio_is_the_default_flagged_track(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), audio(2, "jpn", "ac3", 6), audio(3, "eng", "dts", 6)};
    t[1].is_default = true;
    bs_track_choice c = choose(t, N(t), NULL, 0, NULL, 0, NULL);
    CHECK_INT(c.audio_id, 2);
    CHECK_INT(c.audio_by, BS_TRACK_BY_DEFAULT);
}

static void test_audio_without_a_default_is_the_first_track(void)
{
    bs_player_track t[] = {audio(4, "jpn", "ac3", 6), audio(5, "eng", "ac3", 6)};
    CHECK_INT(choose(t, N(t), NULL, 0, NULL, 0, NULL).audio_id, 4);
}

/* Ticket 49: empty audio_languages try subtitle_languages in order, then the default. */
static void test_empty_audio_languages_fall_back_to_subtitle_languages(void)
{
    /* The Empire Strikes Back: Italian flagged default, English second. */
    bs_player_track t[] = {audio(1, "ita", "dts", 6), audio(2, "eng", "dts", 6), audio(3, "fre", "ac3", 6)};
    t[0].is_default = true;
    bs_track_choice c = plain(t, N(t));
    CHECK_INT(c.audio_id, 2);
    CHECK_INT(c.audio_by, BS_TRACK_BY_SUBTITLE_LANGUAGES);
    const char *const fr_en[] = {"fr", "en"};
    CHECK_INT(choose(t, N(t), NULL, 0, fr_en, 2, NULL).audio_id, 3); /* in order */
    const char *const de[] = {"de"};
    c = choose(t, N(t), NULL, 0, de, 1, NULL);
    CHECK_INT(c.audio_id, 1); /* none of them in the file: the default */
    CHECK_INT(c.audio_by, BS_TRACK_BY_DEFAULT);
    /* audio_languages set: only those, then the default, never subtitle_languages. */
    const char *const ja[] = {"ja"};
    CHECK_INT(choose(t, N(t), ja, 1, EN, 1, NULL).audio_id, 1);
}

static void test_audio_never_picks_a_commentary_track(void)
{
    bs_player_track t[] = {audio(1, "eng", "aac", 2), audio(2, "eng", "ac3", 6)};
    t[0].title = "Director's Commentary";
    t[0].is_default = true; /* flagged default, but a commentary */
    CHECK_INT(plain(t, N(t)).audio_id, 2);
    bs_player_track only[] = {audio(1, "eng", "aac", 2)};
    only[0].title = "Commentary with the cast";
    CHECK_INT(plain(only, 1).audio_id, 0); /* no opinion: the Player keeps its own */
}

static void test_audio_languages_prefer_a_language(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), audio(2, "jpn", "ac3", 6), audio(3, "fre", "ac3", 6)};
    t[0].is_default = true;
    const char *const ja_fr[] = {"ja", "fr"};
    CHECK_INT(choose(t, N(t), ja_fr, 2, EN, 1, NULL).audio_id, 2);
    const char *const fr[] = {"fr"};
    CHECK_INT(choose(t, N(t), fr, 1, EN, 1, NULL).audio_id, 3); /* three-letter tags match two-letter config */
    const char *const de[] = {"de"};
    CHECK_INT(choose(t, N(t), de, 1, EN, 1, NULL).audio_id, 1); /* none in the file: the default */
}

static void test_audio_language_prefers_the_default_flagged_one_of_it(void)
{
    bs_player_track t[] = {audio(1, "eng", "aac", 2), audio(2, "eng", "truehd", 8)};
    t[1].is_default = true;
    const char *const en[] = {"en"};
    CHECK_INT(choose(t, N(t), en, 1, EN, 1, NULL).audio_id, 2);
}

static void test_remembered_audio_wins_over_everything(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), audio(2, "jpn", "ac3", 6)};
    t[0].is_default = true;
    bs_track_memory mem = {.has_audio = true, .audio_lang = "ja"};
    const char *const en[] = {"en"};
    CHECK_INT(choose(t, N(t), en, 1, EN, 1, &mem).audio_id, 2);
    strcpy(mem.audio_lang, "de"); /* a language this file doesn't have: the table */
    CHECK_INT(choose(t, N(t), en, 1, EN, 1, &mem).audio_id, 1);
}

/* ---- Subtitles ---------------------------------------------------------------------- */

static void test_subtitles_are_off_when_the_audio_is_the_households(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), sub(10, "eng", NULL), sub(11, "eng", "SDH")};
    bs_track_choice c = plain(t, N(t));
    CHECK_INT(c.audio_id, 1);
    CHECK_INT(c.subtitle_id, 0);
}

static void test_forced_subtitles_come_on_in_the_households_language(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), sub(10, "eng", NULL), sub(11, "eng", NULL), sub(12, "spa", NULL)};
    t[2].forced = true;
    t[3].forced = true; /* forced, but not in the Household's language */
    CHECK_INT(plain(t, N(t)).subtitle_id, 11);
}

static void test_forced_by_title_forced_or_foreign(void)
{
    bs_player_track a[] = {audio(1, "eng", "ac3", 6), sub(10, "eng", "English"), sub(11, "eng", "English [Forced]")};
    CHECK_INT(plain(a, N(a)).subtitle_id, 11);
    bs_player_track b[] = {audio(1, "eng", "ac3", 6), sub(10, "eng", "English"), sub(11, "eng", "Foreign Parts Only")};
    CHECK_INT(plain(b, N(b)).subtitle_id, 11);
}

static void test_foreign_audio_turns_on_full_subtitles_in_the_households_language(void)
{
    bs_player_track t[] = {audio(1, "jpn", "ac3", 6), sub(10, "spa", NULL), sub(11, "eng", "English SDH"), sub(12, "eng", NULL)};
    bs_track_choice c = plain(t, N(t));
    CHECK_INT(c.audio_id, 1);
    CHECK_INT(c.subtitle_id, 12); /* full over SDH, and over other languages */
}

static void test_sdh_is_used_when_there_is_no_full_track(void)
{
    bs_player_track t[] = {audio(1, "jpn", "ac3", 6), sub(10, "eng", "English CC")};
    CHECK_INT(plain(t, N(t)).subtitle_id, 10);
    bs_player_track flagged[] = {audio(1, "jpn", "ac3", 6), sub(10, "eng", NULL)};
    flagged[1].hearing_impaired = true;
    CHECK_INT(plain(flagged, N(flagged)).subtitle_id, 10);
}

static void test_foreign_audio_without_full_subtitles_falls_back_to_forced(void)
{
    bs_player_track t[] = {audio(1, "jpn", "ac3", 6), sub(10, "eng", "Forced"), sub(11, "spa", NULL)};
    CHECK_INT(plain(t, N(t)).subtitle_id, 10);
    bs_player_track none[] = {audio(1, "jpn", "ac3", 6), sub(10, "spa", NULL)};
    CHECK_INT(plain(none, N(none)).subtitle_id, 0);
}

static void test_und_audio_counts_as_the_households_language(void)
{
    bs_player_track t[] = {audio(1, "und", "ac3", 6), sub(10, "eng", NULL), sub(11, "eng", "Forced")};
    CHECK_INT(plain(t, N(t)).subtitle_id, 11); /* only the forced one */
    bs_player_track untagged[] = {audio(1, NULL, "ac3", 6), sub(10, "eng", NULL)};
    CHECK_INT(plain(untagged, N(untagged)).subtitle_id, 0);
}

static void test_subtitle_languages_are_in_order_of_preference(void)
{
    const char *const en_es[] = {"en", "es"};
    bs_player_track t[] = {audio(1, "jpn", "ac3", 6), sub(10, "spa", NULL), sub(11, "eng", NULL)};
    CHECK_INT(choose(t, N(t), NULL, 0, en_es, 2, NULL).subtitle_id, 11);
    /* English audio is the Household's language too: nothing turns on. */
    bs_player_track en[] = {audio(1, "eng", "ac3", 6), sub(10, "spa", NULL)};
    CHECK_INT(choose(en, N(en), NULL, 0, en_es, 2, NULL).subtitle_id, 0);
    /* Chosen audio decides, not the first track: audio_languages picks Japanese. */
    const char *const ja[] = {"ja"};
    bs_player_track mixed[] = {audio(1, "eng", "ac3", 6), audio(2, "jpn", "ac3", 6), sub(10, "eng", NULL)};
    CHECK_INT(choose(mixed, N(mixed), ja, 1, en_es, 2, NULL).subtitle_id, 10);
}

static void test_a_commentary_subtitle_is_never_chosen(void)
{
    bs_player_track t[] = {audio(1, "jpn", "ac3", 6), sub(10, "eng", "Director's Commentary"), sub(11, "eng", NULL)};
    CHECK_INT(plain(t, N(t)).subtitle_id, 11);
}

/* ---- Remembered subtitle choices ---------------------------------------------------- */

static void test_remembered_off_beats_foreign_audio(void)
{
    bs_player_track t[] = {audio(1, "jpn", "ac3", 6), sub(10, "eng", NULL)};
    bs_track_memory mem = {.has_subtitles = true, .sub_kind = BS_TRACK_OFF};
    CHECK_INT(choose(t, N(t), NULL, 0, EN, 1, &mem).subtitle_id, 0);
}

static void test_remembered_subtitles_win_over_the_defaults(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), sub(10, "eng", NULL), sub(11, "eng", "SDH"), sub(12, "spa", NULL),
                           sub(13, "eng", "Forced")};
    bs_track_memory mem = {.has_subtitles = true, .sub_lang = "en", .sub_kind = BS_TRACK_SDH};
    CHECK_INT(choose(t, N(t), NULL, 0, EN, 1, &mem).subtitle_id, 11);
    mem = (bs_track_memory){.has_subtitles = true, .sub_lang = "es", .sub_kind = BS_TRACK_FULL};
    CHECK_INT(choose(t, N(t), NULL, 0, EN, 1, &mem).subtitle_id, 12);
    mem = (bs_track_memory){.has_subtitles = true, .sub_lang = "en", .sub_kind = BS_TRACK_FULL};
    CHECK_INT(choose(t, N(t), NULL, 0, EN, 1, &mem).subtitle_id, 10);
}

static void test_a_remembered_kind_missing_from_this_file_falls_back(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), sub(10, "eng", NULL)};
    bs_track_memory mem = {.has_subtitles = true, .sub_lang = "en", .sub_kind = BS_TRACK_SDH};
    CHECK_INT(choose(t, N(t), NULL, 0, EN, 1, &mem).subtitle_id, 10); /* the same language, full */
    mem = (bs_track_memory){.has_subtitles = true, .sub_lang = "de", .sub_kind = BS_TRACK_FULL};
    CHECK_INT(choose(t, N(t), NULL, 0, EN, 1, &mem).subtitle_id, 0); /* a language it lacks: the table */
    mem = (bs_track_memory){.has_subtitles = true, .sub_lang = "en", .sub_kind = BS_TRACK_FORCED};
    CHECK_INT(choose(t, N(t), NULL, 0, EN, 1, &mem).subtitle_id, 0); /* no forced track: the table (off) */
}

/* ---- Subtitles for an audio, and the log's account (ticket 50) -------------------------- */

static void test_subtitles_for_a_given_audio(void)
{
    bs_track_prefs prefs = {NULL, 0, EN, 1};
    bs_player_track t[] = {audio(1, "ita", "dts", 6), audio(2, "eng", "dts", 6), sub(10, "eng", NULL),
                           sub(11, "eng", "Forced")};
    bs_track_choice c = bs_track_choose_subtitles(t, N(t), &prefs, NULL, 1);
    CHECK_INT(c.subtitle_id, 10); /* Italian: the full English ones */
    CHECK_INT(c.subtitles_by, BS_TRACK_BY_FOREIGN_AUDIO);
    c = bs_track_choose_subtitles(t, N(t), &prefs, NULL, 2);
    CHECK_INT(c.subtitle_id, 11); /* English: only the forced */
    CHECK_INT(c.subtitles_by, BS_TRACK_BY_FORCED);
    CHECK_INT(c.audio_id, 2);
    c = bs_track_choose_subtitles(t, N(t), &prefs, NULL, 0);
    CHECK_STR(c.audio_lang, "und"); /* no audio: counts as the Household's */
    CHECK_INT(c.subtitle_id, 11);
}

static void test_the_log_says_what_is_remembered_and_what_the_rules_chose(void)
{
    bs_player_track t[] = {audio(1, "ita", "dts", 6), audio(2, "eng", "dts", 6), sub(1, "eng", NULL),
                           sub(2, "spa", NULL)};
    t[0].is_default = true;
    bs_track_memory mem = {.has_audio = true, .audio_lang = "en"};
    bs_track_choice c = choose(t, N(t), NULL, 0, EN, 1, &mem);
    char *s = bs_track_describe(t, N(t), &c);
    CHECK_STR(s, "audio #2 English (remembered), subtitles off (rule: audio is English)");
    free(s);
    const char *const it[] = {"it"};
    c = choose(t, N(t), it, 1, EN, 1, NULL);
    s = bs_track_describe(t, N(t), &c);
    CHECK_STR(s, "audio #1 Italian (rule: audio_languages), subtitles #1 English (rule: audio is Italian)");
    free(s);
    mem = (bs_track_memory){.has_audio = true, .audio_lang = "de", .has_subtitles = true, .sub_lang = "es",
                            .sub_kind = BS_TRACK_FULL};
    c = choose(t, N(t), NULL, 0, EN, 1, &mem);
    s = bs_track_describe(t, N(t), &c);
    CHECK_STR(s, "audio #2 English (rule: subtitle_languages; the remembered language isn't in this file), "
                 "subtitles #2 Spanish (remembered)");
    free(s);
    const char *const fr[] = {"fr"};
    c = choose(t, N(t), NULL, 0, fr, 1, NULL);
    s = bs_track_describe(t, N(t), &c);
    CHECK_STR(s, "audio #1 Italian (rule: the file's default), subtitles off (rule: audio is Italian, none in "
                 "subtitle_languages)");
    free(s);
    c = choose(NULL, 0, NULL, 0, EN, 1, NULL);
    s = bs_track_describe(NULL, 0, &c);
    CHECK_STR(s, "audio as the Player chose (no track to choose), subtitles off (rule: audio is undetermined)");
    free(s);
}

/* Ticket 51: the load line names the chosen track ids ("audio #1",
 * "subtitles off"), never the bare numbers that read as counts
 * ("audio 1, subtitles 0"). */
static void test_the_log_names_track_ids_not_counts(void)
{
    bs_player_track t[] = {audio(1, "eng", "truehd", 8)};
    bs_track_choice c = choose(t, N(t), NULL, 0, EN, 1, NULL);
    char *s = bs_track_describe(t, N(t), &c);
    CHECK_STR(s, "audio #1 English (rule: subtitle_languages), subtitles off (rule: audio is English)");
    CHECK(strstr(s, "audio 1") == NULL && strstr(s, "subtitles 0") == NULL);
    free(s);
    bs_player_track u[] = {audio(1, "eng", "ac3", 6), audio(3, "fra", "ac3", 6), sub(2, "eng", NULL),
                           sub(4, "fra", NULL)};
    const char *const fr[] = {"fr"};
    c = choose(u, N(u), fr, 1, EN, 1, NULL);
    s = bs_track_describe(u, N(u), &c);
    CHECK_STR(s, "audio #3 French (rule: audio_languages), subtitles #2 English (rule: audio is French)");
    free(s);
}

/* ---- Tags and kinds ----------------------------------------------------------------- */

static void test_language_tags_normalize(void)
{
    char out[BS_LANG_MAX];
    bs_lang_normalize("eng", out);
    CHECK_STR(out, "en");
    bs_lang_normalize("EN-us", out);
    CHECK_STR(out, "en");
    bs_lang_normalize("fra", out);
    CHECK_STR(out, "fr");
    bs_lang_normalize("fre", out);
    CHECK_STR(out, "fr");
    bs_lang_normalize("ger", out);
    CHECK_STR(out, "de");
    bs_lang_normalize("nob", out);
    CHECK_STR(out, "no");
    bs_lang_normalize("", out);
    CHECK_STR(out, "und");
    bs_lang_normalize(NULL, out);
    CHECK_STR(out, "und");
    bs_lang_normalize("zxx", out);
    CHECK_STR(out, "und");
    bs_lang_normalize("tlh", out); /* unknown to the table: kept */
    CHECK_STR(out, "tlh");
    CHECK_STR(bs_lang_name("jpn"), "Japanese");
    CHECK(bs_lang_name("tlh") == NULL);
}

static void test_track_kinds(void)
{
    bs_player_track t = sub(1, "eng", "English CC");
    CHECK_INT(bs_track_kind_of(&t), BS_TRACK_SDH);
    t = sub(1, "eng", "Accented dialogue");
    CHECK_INT(bs_track_kind_of(&t), BS_TRACK_FULL); /* "cc" inside a word is not CC */
    t = sub(1, "eng", "Full");
    t.forced = true;
    CHECK_INT(bs_track_kind_of(&t), BS_TRACK_FORCED);
    t = sub(1, "eng", "English (SDH)");
    CHECK_INT(bs_track_kind_of(&t), BS_TRACK_SDH);
    t = audio(1, "eng", "aac", 2);
    t.title = "Commentary";
    CHECK_INT(bs_track_kind_of(&t), BS_TRACK_COMMENTARY);
    bs_track_kind k;
    CHECK(bs_track_kind_parse("sdh", &k) && k == BS_TRACK_SDH);
    CHECK(!bs_track_kind_parse("bogus", &k));
}

/* ---- Picker contents ---------------------------------------------------------------- */

static bs_track_menu menu(const bs_player_track *t, size_t n, bool want_audio, int64_t current, bool expanded)
{
    bs_track_prefs prefs = {NULL, 0, EN, 1};
    bs_track_menu m;
    bs_track_menu_build(t, n, want_audio, &prefs, current, expanded, NULL, &m);
    return m;
}

static void test_audio_labels(void)
{
    bs_player_track t[] = {audio(1, "eng", "truehd", 8), audio(2, "eng", "ac3", 6), audio(3, "eng", "aac", 2),
                           audio(4, "eng", "dts", 6), audio(5, "eng", "eac3", 6)};
    t[0].codec_profile = "Dolby TrueHD + Dolby Atmos";
    t[3].codec_profile = "DTS-HD MA";
    bs_track_menu m = menu(t, N(t), true, 1, false);
    CHECK_INT(m.count, 5);
    CHECK_STR(m.entries[0].label, "English · TrueHD Atmos 7.1");
    CHECK_STR(m.entries[1].label, "English · Dolby Digital 5.1");
    CHECK_STR(m.entries[2].label, "English · AAC Stereo");
    CHECK_STR(m.entries[3].label, "English · DTS-HD MA 5.1");
    CHECK_STR(m.entries[4].label, "English · Dolby Digital Plus 5.1");
    CHECK(m.entries[0].selected && !m.entries[1].selected);
    bs_track_menu_free(&m);
}

static void test_subtitle_labels_and_off_first(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), sub(10, "eng", NULL), sub(11, "eng", "SDH"), sub(12, "eng", "Forced")};
    bs_track_menu m = menu(t, N(t), false, 0, false);
    CHECK_INT(m.count, 4);
    CHECK_STR(m.entries[0].label, "Off");
    CHECK(m.entries[0].off && m.entries[0].selected);
    CHECK_STR(m.entries[1].label, "English");
    CHECK_STR(m.entries[2].label, "English (SDH)");
    CHECK_STR(m.entries[3].label, "English (forced)");
    CHECK_INT(m.entries[1].track_id, 10);
    CHECK_INT(m.entries[2].kind, BS_TRACK_SDH);
    CHECK_STR(m.entries[2].lang, "en");
    bs_track_menu_free(&m);
    m = menu(t, N(t), false, 11, false); /* playing the SDH track: Off isn't selected */
    CHECK(!m.entries[0].selected && m.entries[2].selected);
    bs_track_menu_free(&m);
}

static void test_commentary_label(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), audio(2, "eng", "aac", 2), audio(3, "und", "aac", 2)};
    t[1].title = "Commentary by the director";
    t[2].title = "Commentary";
    bs_track_menu m = menu(t, N(t), true, 1, false);
    CHECK_INT(m.count, 3);
    CHECK_STR(m.entries[1].label, "English · Commentary · AAC Stereo");
    CHECK_STR(m.entries[2].label, "Commentary · AAC Stereo");
    CHECK_INT(m.entries[1].kind, BS_TRACK_COMMENTARY);
    bs_track_menu_free(&m);
}

static void test_identical_looking_tracks_are_one_entry(void)
{
    /* Same language, kind and codec: dozens of PGS tracks in one file. */
    bs_player_track t[] = {sub(10, "eng", NULL), sub(11, "eng", NULL), sub(12, "eng", "SDH"), sub(13, "eng", "SDH"),
                           audio(1, "eng", "ac3", 6), audio(2, "eng", "ac3", 6)};
    t[1].is_default = true;
    bs_track_menu m = menu(t, N(t), false, 0, false);
    CHECK_INT(m.count, 3); /* Off, English, English (SDH) */
    CHECK_INT(m.entries[1].track_id, 11); /* the default-flagged one stands for the group */
    bs_track_menu_free(&m);
    m = menu(t, N(t), true, 0, false);
    CHECK_INT(m.count, 1);
    bs_track_menu_free(&m);
    /* The merged group is selected when any of its tracks plays. */
    m = menu(t, N(t), false, 10, false);
    CHECK(m.entries[1].selected);
    bs_track_menu_free(&m);
}

static void test_look_alikes_of_different_codecs_stay_apart_and_are_told_apart(void)
{
    bs_player_track t[] = {sub(10, "eng", NULL), sub(11, "eng", NULL)};
    t[1].codec = "hdmv_pgs_subtitle";
    bs_track_menu m = menu(t, N(t), false, 0, false);
    CHECK_INT(m.count, 3);
    CHECK_STR(m.entries[1].label, "English · SRT");
    CHECK_STR(m.entries[2].label, "English · PGS");
    bs_track_menu_free(&m);
}

/* PB-7: two English ASS tracks of an anime file. Different titles are not
 * duplicates: both are entries, each named by its title. */
static void test_tracks_with_different_titles_stay_apart(void)
{
    bs_player_track t[] = {audio(1, "jpn", "flac", 2), sub(1, "eng", "Signs & Songs"), sub(2, "eng", "Full Subtitles")};
    t[0].is_default = true;
    t[1].codec = t[2].codec = "ass";
    t[1].is_default = true;
    bs_track_menu m = menu(t, N(t), false, 1, false);
    CHECK_INT(m.count, 3);
    CHECK_STR(m.entries[1].label, "English · Signs & Songs");
    CHECK_INT(m.entries[1].track_id, 1);
    CHECK_STR(m.entries[2].label, "English · Full Subtitles");
    CHECK_INT(m.entries[2].track_id, 2);
    bs_track_menu_free(&m);
    /* The same title, or a title on one entry only, adds nothing when the
     * entries are already told apart. */
    bs_player_track u[] = {sub(10, "eng", "English"), sub(11, "eng", "English"), sub(12, "spa", "Español")};
    m = menu(u, N(u), false, 0, true);
    CHECK_INT(m.count, 3); /* Off, English, Spanish */
    CHECK_STR(m.entries[1].label, "English");
    CHECK_STR(m.entries[2].label, "Spanish");
    bs_track_menu_free(&m);
}

/* PB-7: the film's audio and an Audio Description track, alike but for the
 * title; the description carries the default flag. */
static void test_audio_description_is_its_own_entry(void)
{
    bs_player_track t[] = {audio(1, "eng", "eac3", 6), audio(2, "eng", "eac3", 6)};
    t[0].title = "Surround 5.1";
    t[1].title = "Audio Description";
    t[1].is_default = true;
    bs_track_menu m = menu(t, N(t), true, 2, false);
    CHECK_INT(m.count, 2);
    CHECK_STR(m.entries[0].label, "English · Dolby Digital Plus 5.1 · Surround 5.1");
    CHECK_INT(m.entries[0].track_id, 1);
    CHECK(!m.entries[0].selected);
    CHECK_STR(m.entries[1].label, "English · Dolby Digital Plus 5.1 · Audio Description");
    CHECK_INT(m.entries[1].track_id, 2);
    CHECK(m.entries[1].selected);
    bs_track_menu_free(&m);
}

/* Ticket 28: purpose words in a title, as whole words, any case. */
static void test_purpose_words_in_a_title(void)
{
    const char *purpose[] = {"Commentary", "Audio Description", "English (described)", "Description",
                             "English AD", "AD", "Signs & Songs", "Signs", "Songs", "English SDH",
                             "Hearing Impaired", "Karaoke", "Isolated Score", "SCORE",
                             "Director's Commentary", "Director’s Cut audio", "Directors track"};
    for (size_t i = 0; i < N(purpose); i++)
        CHECK(bs_track_title_has_purpose(purpose[i]));
    const char *plain_titles[] = {NULL, "", "English", "Main", "English 5.1", "Surround 5.1", "Stereo",
                                  "Dolby Digital Plus", "Adventure", "Bad", "Scorers", "Full Subtitles",
                                  "Director", "Directorship", "Songsmith", "Designs", "Hearing"};
    for (size_t i = 0; i < N(plain_titles); i++)
        CHECK(!bs_track_title_has_purpose(plain_titles[i]));
}

/* Ticket 28: an untitled film track beside an "Audio Description" one is
 * two entries; the title names the one that has it. */
static void test_untitled_film_audio_and_audio_description_are_two_entries(void)
{
    bs_player_track t[] = {audio(1, "eng", "eac3", 6), audio(2, "eng", "eac3", 6)};
    t[1].title = "Audio Description";
    t[1].is_default = true;
    bs_track_menu m = menu(t, N(t), true, 1, false);
    CHECK_INT(m.count, 2);
    CHECK_STR(m.entries[0].label, "English · Dolby Digital Plus 5.1");
    CHECK_INT(m.entries[0].track_id, 1);
    CHECK(m.entries[0].selected);
    CHECK_STR(m.entries[1].label, "English · Dolby Digital Plus 5.1 · Audio Description");
    CHECK_INT(m.entries[1].track_id, 2);
    bs_track_menu_free(&m);
}

/* Ticket 28: a title that only restates the label still merges with an
 * untitled look-alike. */
static void test_untitled_and_english_titled_subtitles_are_one_entry(void)
{
    bs_player_track t[] = {sub(10, "eng", NULL), sub(11, "eng", "English")};
    bs_track_menu m = menu(t, N(t), false, 0, false);
    CHECK_INT(m.count, 2); /* Off, English */
    CHECK_STR(m.entries[1].label, "English");
    bs_track_menu_free(&m);
}

/* Ticket 28: "Signs & Songs" beside untitled full subtitles, either order. */
static void test_signs_and_songs_and_untitled_full_subtitles_are_two_entries(void)
{
    bs_player_track t[] = {sub(1, "eng", "Signs & Songs"), sub(2, "eng", NULL)};
    t[0].codec = t[1].codec = "ass";
    t[0].is_default = true;
    bs_track_menu m = menu(t, N(t), false, 0, false);
    CHECK_INT(m.count, 3);
    CHECK_STR(m.entries[1].label, "English · Signs & Songs");
    CHECK_INT(m.entries[1].track_id, 1);
    CHECK_STR(m.entries[2].label, "English");
    CHECK_INT(m.entries[2].track_id, 2);
    bs_track_menu_free(&m);
    bs_player_track u[] = {sub(2, "eng", NULL), sub(1, "eng", "Signs & Songs")};
    u[0].codec = u[1].codec = "ass";
    m = menu(u, N(u), false, 0, false);
    CHECK_INT(m.count, 3);
    CHECK_STR(m.entries[1].label, "English");
    CHECK_STR(m.entries[2].label, "English · Signs & Songs");
    CHECK_INT(m.entries[2].track_id, 1);
    bs_track_menu_free(&m);
}

/* Ticket 28: "English 5.1" restates language and layout: one entry. */
static void test_untitled_and_english_5_1_audio_are_one_entry(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), audio(2, "eng", "ac3", 6)};
    t[1].title = "English 5.1";
    bs_track_menu m = menu(t, N(t), true, 1, false);
    CHECK_INT(m.count, 1);
    CHECK_STR(m.entries[0].label, "English · Dolby Digital 5.1");
    CHECK_INT(m.entries[0].track_id, 1);
    bs_track_menu_free(&m);
}

/* PB-10: look-alikes the codec name doesn't separate are numbered 1, 2, 3. */
static void test_look_alikes_the_codec_doesnt_separate_are_numbered(void)
{
    bs_player_track t[] = {audio(1, "eng", "pcm_s16le", 2), audio(2, "eng", "pcm_s24le", 2),
                           audio(3, "eng", "pcm_bluray", 2)};
    bs_track_menu m = menu(t, N(t), true, 1, false);
    CHECK_INT(m.count, 3);
    CHECK_STR(m.entries[0].label, "English · PCM Stereo (1)");
    CHECK_STR(m.entries[1].label, "English · PCM Stereo (2)");
    CHECK_STR(m.entries[2].label, "English · PCM Stereo (3)");
    bs_track_menu_free(&m);
    m = menu(t, 2, true, 1, false);
    CHECK_STR(m.entries[0].label, "English · PCM Stereo (1)");
    CHECK_STR(m.entries[1].label, "English · PCM Stereo (2)");
    bs_track_menu_free(&m);
}

/* PB-14: "forced" counts as a word, and not after "non" or "not". */
static void test_non_forced_in_a_title_is_not_forced(void)
{
    bs_player_track a[] = {audio(1, "eng", "eac3", 6), sub(1, "eng", "English (Non-Forced)")};
    a[0].is_default = true;
    CHECK_INT(bs_track_kind_of(&a[1]), BS_TRACK_FULL);
    CHECK_INT(plain(a, N(a)).subtitle_id, 0); /* English audio: no subtitles by themselves */
    bs_track_menu m = menu(a, N(a), false, 0, false);
    CHECK_STR(m.entries[1].label, "English");
    bs_track_menu_free(&m);
    const char *full[] = {"Non Forced", "NonForced", "not forced", "Unforced", "Forcedly"};
    for (size_t i = 0; i < N(full); i++) {
        bs_player_track t = sub(1, "eng", full[i]);
        CHECK_INT(bs_track_kind_of(&t), BS_TRACK_FULL);
    }
    const char *forced[] = {"Forced", "English [Forced]", "Forced (non-English parts)", "eng.forced",
                            "Not SDH, Forced"};
    for (size_t i = 0; i < N(forced); i++) {
        bs_player_track t = sub(1, "eng", forced[i]);
        CHECK_INT(bs_track_kind_of(&t), BS_TRACK_FORCED);
    }
}

static void test_und_tracks_show_as_unknown_numbers_or_their_title(void)
{
    bs_player_track t[] = {sub(10, "und", NULL), sub(11, NULL, NULL), sub(12, "und", "Signs & Songs"), sub(13, "eng", NULL)};
    bs_track_menu m = menu(t, N(t), false, 0, false);
    CHECK_INT(m.count, 5);
    CHECK_STR(m.entries[1].label, "English");       /* preferred languages first... */
    CHECK_STR(m.entries[2].label, "Unknown 1");     /* ...then und, which counts as the Household's */
    CHECK_STR(m.entries[3].label, "Unknown 2");
    CHECK_STR(m.entries[4].label, "Signs & Songs");
    bs_track_menu_free(&m);
}

static void test_other_languages_are_under_more_languages(void)
{
    bs_player_track t[] = {audio(1, "jpn", "ac3", 6), audio(2, "eng", "ac3", 6), audio(3, "fre", "ac3", 2)};
    bs_track_menu m = menu(t, N(t), true, 1, false);
    CHECK_INT(m.count, 3); /* English; the playing Japanese stays visible; More languages… */
    CHECK_STR(m.entries[0].label, "English · Dolby Digital 5.1");
    CHECK_STR(m.entries[1].label, "Japanese · Dolby Digital 5.1");
    CHECK(m.entries[1].selected);
    CHECK_STR(m.entries[2].label, "More languages…");
    CHECK(m.entries[2].more && m.entries[2].track_id == 0);
    bs_track_menu_free(&m);
    m = menu(t, N(t), true, 1, true);
    CHECK_INT(m.count, 3);
    CHECK_STR(m.entries[2].label, "French · Dolby Digital Stereo");
    bs_track_menu_free(&m);
    /* Nothing to expand: no More languages… */
    bs_player_track one[] = {audio(1, "eng", "ac3", 6)};
    m = menu(one, 1, true, 1, false);
    CHECK_INT(m.count, 1);
    bs_track_menu_free(&m);
}

/* ---- The Auto entry (ticket 50) -------------------------------------------------------- */

static bs_track_menu auto_menu(const bs_player_track *t, size_t n, bool want_audio, int64_t current,
                               bs_track_auto a)
{
    bs_track_prefs prefs = {NULL, 0, EN, 1};
    bs_track_menu m;
    bs_track_menu_build(t, n, want_audio, &prefs, current, false, &a, &m);
    return m;
}

static void test_auto_comes_first_and_names_what_the_rules_choose(void)
{
    bs_player_track t[] = {audio(1, "ita", "dts", 6), audio(2, "eng", "dts", 6), sub(10, "eng", NULL),
                           sub(11, "eng", "Forced"), sub(12, "eng", "SDH")};
    bs_track_menu m = auto_menu(t, N(t), true, 2, (bs_track_auto){.following = true, .resolves_to = 2});
    CHECK_STR(m.entries[0].label, "Auto (English · DTS 5.1)");
    CHECK(m.entries[0].is_auto && m.entries[0].selected && !m.entries[0].chosen);
    CHECK_INT(m.entries[0].track_id, 0);
    CHECK_STR(m.entries[1].label, "English · DTS 5.1");
    CHECK(!m.entries[1].selected); /* Auto is the selected entry, not the track it plays */
    bs_track_menu_free(&m);
    /* Subtitles: Auto, then Off; the inner kind loses its parentheses. */
    m = auto_menu(t, N(t), false, 11, (bs_track_auto){.following = true, .resolves_to = 11});
    CHECK_STR(m.entries[0].label, "Auto (English forced)");
    CHECK_STR(m.entries[1].label, "Off");
    CHECK(m.entries[0].selected && !m.entries[1].selected);
    bs_track_menu_free(&m);
    m = auto_menu(t, N(t), false, 12, (bs_track_auto){.following = true, .resolves_to = 12});
    CHECK_STR(m.entries[0].label, "Auto (English SDH)");
    bs_track_menu_free(&m);
    m = auto_menu(t, N(t), false, 0, (bs_track_auto){.following = true, .resolves_to = 0});
    CHECK_STR(m.entries[0].label, "Auto (Off)");
    CHECK(!m.entries[1].selected); /* Off plays, but through Auto */
    bs_track_menu_free(&m);
}

static void test_a_remembered_pick_is_selected_and_chosen(void)
{
    bs_player_track t[] = {audio(1, "eng", "dts", 6), sub(10, "eng", NULL), sub(11, "eng", "Forced")};
    bs_track_menu m = auto_menu(t, N(t), false, 0, (bs_track_auto){.chosen = true, .resolves_to = 11});
    CHECK_STR(m.entries[0].label, "Auto (English forced)");
    CHECK(!m.entries[0].selected && !m.entries[0].chosen);
    CHECK(m.entries[1].off && m.entries[1].selected && m.entries[1].chosen); /* a picked Off */
    bs_track_menu_free(&m);
    m = auto_menu(t, N(t), false, 10, (bs_track_auto){.chosen = true, .resolves_to = 11});
    CHECK(m.entries[2].selected && m.entries[2].chosen && !m.entries[1].selected);
    bs_track_menu_free(&m);
    /* A pick for this time only (a commentary): selected, not chosen. */
    bs_player_track a[] = {audio(1, "eng", "dts", 6), audio(2, "eng", "aac", 2)};
    a[1].title = "Commentary";
    m = auto_menu(a, N(a), true, 2, (bs_track_auto){.resolves_to = 1});
    CHECK(!m.entries[0].selected && m.entries[2].selected && !m.entries[2].chosen);
    bs_track_menu_free(&m);
}

static void test_auto_labels_with_no_tracks_only_forced_and_und_audio(void)
{
    bs_track_menu m = auto_menu(NULL, 0, true, 0, (bs_track_auto){.following = true});
    CHECK_INT(m.count, 1);
    CHECK_STR(m.entries[0].label, "Auto");
    bs_track_menu_free(&m);
    m = auto_menu(NULL, 0, false, 0, (bs_track_auto){.following = true});
    CHECK_INT(m.count, 2);
    CHECK_STR(m.entries[0].label, "Auto (Off)");
    CHECK_STR(m.entries[1].label, "Off");
    bs_track_menu_free(&m);

    /* Only forced subtitles: English audio turns them on; Italian audio still
     * has nothing fuller, so the forced ones. */
    bs_track_prefs prefs = {NULL, 0, EN, 1};
    bs_player_track f[] = {audio(1, "eng", "ac3", 6), audio(2, "ita", "ac3", 6), sub(10, "eng", "Forced")};
    f[2].forced = true;
    int64_t id = bs_track_choose_subtitles(f, N(f), &prefs, NULL, 1).subtitle_id;
    CHECK_INT(id, 10);
    m = auto_menu(f, N(f), false, id, (bs_track_auto){.following = true, .resolves_to = id});
    CHECK_STR(m.entries[0].label, "Auto (English forced)");
    bs_track_menu_free(&m);
    CHECK_INT(bs_track_choose_subtitles(f, N(f), &prefs, NULL, 2).subtitle_id, 10);

    /* und audio: the rules play it, it counts as the Household's (subtitles off). */
    bs_player_track u[] = {audio(1, "und", "aac", 2), sub(10, "eng", NULL)};
    bs_track_choice c = bs_track_choose(u, N(u), &prefs, NULL);
    CHECK_INT(c.audio_id, 1);
    m = auto_menu(u, N(u), true, 1, (bs_track_auto){.following = true, .resolves_to = c.audio_id});
    CHECK_STR(m.entries[0].label, "Auto (Unknown 1 · AAC Stereo)");
    bs_track_menu_free(&m);
    m = auto_menu(u, N(u), false, 0, (bs_track_auto){.following = true, .resolves_to = c.subtitle_id});
    CHECK_STR(m.entries[0].label, "Auto (Off)");
    bs_track_menu_free(&m);
}

/* What Auto resolves to may be under More languages…: the label still names it. */
static void test_auto_names_a_track_under_more_languages(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), audio(2, "jpn", "ac3", 6)};
    bs_track_menu m = auto_menu(t, N(t), true, 1, (bs_track_auto){.resolves_to = 2});
    CHECK_STR(m.entries[0].label, "Auto (Japanese · Dolby Digital 5.1)");
    CHECK_STR(m.entries[m.count - 1].label, "More languages…");
    bs_track_menu_free(&m);
}

static void test_preferred_languages_follow_the_config_order(void)
{
    bs_player_track t[] = {sub(10, "eng", NULL), sub(11, "spa", NULL), sub(12, "fre", NULL)};
    const char *const es_en[] = {"es", "en"};
    bs_track_prefs prefs = {NULL, 0, es_en, 2};
    bs_track_menu m;
    bs_track_menu_build(t, N(t), false, &prefs, 0, false, NULL, &m);
    CHECK_STR(m.entries[1].label, "Spanish");
    CHECK_STR(m.entries[2].label, "English");
    CHECK_STR(m.entries[3].label, "More languages…");
    bs_track_menu_free(&m);
}

int main(void)
{
    RUN(test_audio_is_the_default_flagged_track);
    RUN(test_audio_without_a_default_is_the_first_track);
    RUN(test_audio_never_picks_a_commentary_track);
    RUN(test_empty_audio_languages_fall_back_to_subtitle_languages);
    RUN(test_audio_languages_prefer_a_language);
    RUN(test_audio_language_prefers_the_default_flagged_one_of_it);
    RUN(test_remembered_audio_wins_over_everything);
    RUN(test_subtitles_are_off_when_the_audio_is_the_households);
    RUN(test_forced_subtitles_come_on_in_the_households_language);
    RUN(test_forced_by_title_forced_or_foreign);
    RUN(test_foreign_audio_turns_on_full_subtitles_in_the_households_language);
    RUN(test_sdh_is_used_when_there_is_no_full_track);
    RUN(test_foreign_audio_without_full_subtitles_falls_back_to_forced);
    RUN(test_und_audio_counts_as_the_households_language);
    RUN(test_subtitle_languages_are_in_order_of_preference);
    RUN(test_a_commentary_subtitle_is_never_chosen);
    RUN(test_remembered_off_beats_foreign_audio);
    RUN(test_remembered_subtitles_win_over_the_defaults);
    RUN(test_a_remembered_kind_missing_from_this_file_falls_back);
    RUN(test_subtitles_for_a_given_audio);
    RUN(test_the_log_says_what_is_remembered_and_what_the_rules_chose);
    RUN(test_the_log_names_track_ids_not_counts);
    RUN(test_language_tags_normalize);
    RUN(test_track_kinds);
    RUN(test_audio_labels);
    RUN(test_subtitle_labels_and_off_first);
    RUN(test_commentary_label);
    RUN(test_identical_looking_tracks_are_one_entry);
    RUN(test_look_alikes_of_different_codecs_stay_apart_and_are_told_apart);
    RUN(test_tracks_with_different_titles_stay_apart);
    RUN(test_audio_description_is_its_own_entry);
    RUN(test_purpose_words_in_a_title);
    RUN(test_untitled_film_audio_and_audio_description_are_two_entries);
    RUN(test_untitled_and_english_titled_subtitles_are_one_entry);
    RUN(test_signs_and_songs_and_untitled_full_subtitles_are_two_entries);
    RUN(test_untitled_and_english_5_1_audio_are_one_entry);
    RUN(test_look_alikes_the_codec_doesnt_separate_are_numbered);
    RUN(test_non_forced_in_a_title_is_not_forced);
    RUN(test_und_tracks_show_as_unknown_numbers_or_their_title);
    RUN(test_other_languages_are_under_more_languages);
    RUN(test_preferred_languages_follow_the_config_order);
    RUN(test_auto_comes_first_and_names_what_the_rules_choose);
    RUN(test_a_remembered_pick_is_selected_and_chosen);
    RUN(test_auto_labels_with_no_tracks_only_forced_and_und_audio);
    RUN(test_auto_names_a_track_under_more_languages);
    return test_report();
}
