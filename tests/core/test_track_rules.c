/* Track Rules (ticket 13): the decision table of wayfinder 16 for audio and
 * subtitles row by row, remembered choices winning, language tags, and the
 * picker's entries and labels with look-alikes merged. Pure: track lists
 * and preferences in, choices and labels out. */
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

static void test_audio_is_the_default_flagged_track(void)
{
    bs_player_track t[] = {audio(1, "eng", "ac3", 6), audio(2, "jpn", "ac3", 6), audio(3, "eng", "dts", 6)};
    t[1].is_default = true;
    CHECK_INT(plain(t, N(t)).audio_id, 2);
}

static void test_audio_without_a_default_is_the_first_track(void)
{
    bs_player_track t[] = {audio(4, "jpn", "ac3", 6), audio(5, "eng", "ac3", 6)};
    CHECK_INT(plain(t, N(t)).audio_id, 4);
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
    bs_track_menu_build(t, n, want_audio, &prefs, current, expanded, &m);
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

static void test_preferred_languages_follow_the_config_order(void)
{
    bs_player_track t[] = {sub(10, "eng", NULL), sub(11, "spa", NULL), sub(12, "fre", NULL)};
    const char *const es_en[] = {"es", "en"};
    bs_track_prefs prefs = {NULL, 0, es_en, 2};
    bs_track_menu m;
    bs_track_menu_build(t, N(t), false, &prefs, 0, false, &m);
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
    RUN(test_language_tags_normalize);
    RUN(test_track_kinds);
    RUN(test_audio_labels);
    RUN(test_subtitle_labels_and_off_first);
    RUN(test_commentary_label);
    RUN(test_identical_looking_tracks_are_one_entry);
    RUN(test_look_alikes_of_different_codecs_stay_apart_and_are_told_apart);
    RUN(test_und_tracks_show_as_unknown_numbers_or_their_title);
    RUN(test_other_languages_are_under_more_languages);
    RUN(test_preferred_languages_follow_the_config_order);
    return test_report();
}
