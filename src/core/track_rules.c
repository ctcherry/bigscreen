#include "core/track_rules.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/util.h"

/* ---- Languages ---------------------------------------------------------------- */

typedef struct lang_row {
    const char *two;
    const char *three_b; /* bibliographic ("fre") */
    const char *three_t; /* terminologic ("fra"), NULL = same */
    const char *name;
} lang_row;

static const lang_row languages[] = {
    {"en", "eng", NULL, "English"},    {"es", "spa", NULL, "Spanish"},    {"fr", "fre", "fra", "French"},
    {"de", "ger", "deu", "German"},    {"it", "ita", NULL, "Italian"},    {"pt", "por", NULL, "Portuguese"},
    {"ja", "jpn", NULL, "Japanese"},   {"ko", "kor", NULL, "Korean"},     {"zh", "chi", "zho", "Chinese"},
    {"ru", "rus", NULL, "Russian"},    {"nl", "dut", "nld", "Dutch"},     {"sv", "swe", NULL, "Swedish"},
    {"da", "dan", NULL, "Danish"},     {"no", "nor", NULL, "Norwegian"},  {"fi", "fin", NULL, "Finnish"},
    {"pl", "pol", NULL, "Polish"},     {"cs", "cze", "ces", "Czech"},     {"sk", "slo", "slk", "Slovak"},
    {"hu", "hun", NULL, "Hungarian"},  {"tr", "tur", NULL, "Turkish"},    {"ar", "ara", NULL, "Arabic"},
    {"he", "heb", NULL, "Hebrew"},     {"hi", "hin", NULL, "Hindi"},      {"el", "gre", "ell", "Greek"},
    {"th", "tha", NULL, "Thai"},       {"uk", "ukr", NULL, "Ukrainian"},  {"ro", "rum", "ron", "Romanian"},
    {"vi", "vie", NULL, "Vietnamese"}, {"id", "ind", NULL, "Indonesian"}, {"bg", "bul", NULL, "Bulgarian"},
    {"hr", "hrv", NULL, "Croatian"},   {"sl", "slv", NULL, "Slovenian"},  {"sr", "srp", NULL, "Serbian"},
    {"ca", "cat", NULL, "Catalan"},    {"is", "ice", "isl", "Icelandic"}, {"fa", "per", "fas", "Persian"},
    {"ms", "may", "msa", "Malay"},     {"ta", "tam", NULL, "Tamil"},      {"te", "tel", NULL, "Telugu"},
    {"lt", "lit", NULL, "Lithuanian"}, {"lv", "lav", NULL, "Latvian"},    {"et", "est", NULL, "Estonian"},
    {"tl", "fil", "tgl", "Filipino"},  {"ga", "gle", NULL, "Irish"},      {"cy", "wel", "cym", "Welsh"},
    {"eu", "baq", "eus", "Basque"},    {"gl", "glg", NULL, "Galician"},   {"bn", "ben", NULL, "Bengali"},
};

static const lang_row *find_language(const char *norm)
{
    for (size_t i = 0; i < sizeof languages / sizeof languages[0]; i++)
        if (strcmp(languages[i].two, norm) == 0)
            return &languages[i];
    return NULL;
}

void bs_lang_normalize(const char *tag, char out[BS_LANG_MAX])
{
    size_t n = 0;
    for (const char *c = tag ? tag : ""; *c && n < BS_LANG_MAX - 1; c++) {
        if (*c == '-' || *c == '_')
            break; /* "en-US" is English */
        out[n++] = (char)tolower((unsigned char)*c);
    }
    out[n] = '\0';
    if (!n || strcmp(out, "und") == 0 || strcmp(out, "zxx") == 0 || strcmp(out, "mis") == 0 ||
        strcmp(out, "mul") == 0) {
        strcpy(out, "und");
        return;
    }
    if (strcmp(out, "nob") == 0 || strcmp(out, "nno") == 0 || strcmp(out, "nb") == 0 || strcmp(out, "nn") == 0) {
        strcpy(out, "no");
        return;
    }
    for (size_t i = 0; i < sizeof languages / sizeof languages[0]; i++) {
        const lang_row *l = &languages[i];
        if (strcmp(out, l->two) == 0 || strcmp(out, l->three_b) == 0 || (l->three_t && strcmp(out, l->three_t) == 0)) {
            strcpy(out, l->two);
            return;
        }
    }
}

const char *bs_lang_name(const char *tag)
{
    char norm[BS_LANG_MAX];
    bs_lang_normalize(tag, norm);
    const lang_row *l = find_language(norm);
    return l ? l->name : NULL;
}

static bool lang_is(const char *tag, const char *norm)
{
    char n[BS_LANG_MAX];
    bs_lang_normalize(tag, n);
    return strcmp(n, norm) == 0;
}

static bool lang_in_list(const char *tag, const char *const *list, size_t count)
{
    for (size_t i = 0; i < count; i++)
        if (lang_is(list[i], tag))
            return true;
    return false;
}

/* ---- Kinds ------------------------------------------------------------------- */

static const char *const kind_names[] = {
    [BS_TRACK_FULL] = "full",
    [BS_TRACK_SDH] = "sdh",
    [BS_TRACK_FORCED] = "forced",
    [BS_TRACK_COMMENTARY] = "commentary",
    [BS_TRACK_OFF] = "off",
};

const char *bs_track_kind_name(bs_track_kind kind) { return kind_names[kind]; }

bool bs_track_kind_parse(const char *name, bs_track_kind *out)
{
    for (size_t i = 0; name && i < sizeof kind_names / sizeof kind_names[0]; i++) {
        if (strcmp(name, kind_names[i]) == 0) {
            *out = (bs_track_kind)i;
            return true;
        }
    }
    return false;
}

static bool contains_ci(const char *haystack, const char *needle)
{
    size_t n = strlen(needle);
    for (const char *h = haystack ? haystack : ""; *h; h++)
        if (bs_strncasecmp(h, needle, n) == 0)
            return true;
    return false;
}

/* `word` as a whole word ("CC" in "English CC", not in "Accent"). */
static bool has_word_ci(const char *haystack, const char *word)
{
    size_t n = strlen(word);
    for (const char *h = haystack ? haystack : ""; *h; h++) {
        if (bs_strncasecmp(h, word, n) != 0)
            continue;
        bool before = h == haystack || !isalnum((unsigned char)h[-1]);
        bool after = !isalnum((unsigned char)h[n]);
        if (before && after)
            return true;
    }
    return false;
}

/* "Forced" as a word in a title, not negated: "English [Forced]" is,
 * "English (Non-Forced)" and "not forced" are not (PB-14). */
static bool says_forced(const char *title)
{
    static const char word[] = "forced";
    const size_t n = sizeof word - 1;
    for (const char *h = title ? title : ""; *h; h++) {
        if (bs_strncasecmp(h, word, n) != 0 || (h > title && isalnum((unsigned char)h[-1])) ||
            isalnum((unsigned char)h[n]))
            continue;
        /* The word before it, past the separators ("Non-", "not "). */
        const char *end = h;
        while (end > title && !isalnum((unsigned char)end[-1]))
            end--;
        const char *start = end;
        while (start > title && isalnum((unsigned char)start[-1]))
            start--;
        size_t len = (size_t)(end - start);
        if (len == 3 && (bs_strncasecmp(start, "non", 3) == 0 || bs_strncasecmp(start, "not", 3) == 0))
            continue;
        return true;
    }
    return false;
}

bool bs_track_title_has_purpose(const char *title)
{
    static const char *const words[] = {
        "commentary", "description", "described", "audio description", "ad",       "signs",
        "songs",      "sdh",         "hearing impaired", "karaoke",   "isolated", "score",
        "director's", "director’s", "directors",
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (has_word_ci(title, words[i]))
            return true;
    return false;
}

bs_track_kind bs_track_kind_of(const bs_player_track *t)
{
    if (contains_ci(t->title, "commentary"))
        return BS_TRACK_COMMENTARY;
    if (t->audio)
        return BS_TRACK_FULL;
    if (t->forced || says_forced(t->title) || contains_ci(t->title, "foreign"))
        return BS_TRACK_FORCED;
    if (t->hearing_impaired || has_word_ci(t->title, "sdh") || has_word_ci(t->title, "cc") ||
        contains_ci(t->title, "hearing impaired") || contains_ci(t->title, "hard of hearing"))
        return BS_TRACK_SDH;
    return BS_TRACK_FULL;
}

/* ---- The decision table --------------------------------------------------------- */

#define KIND(k) (1u << (k))

/* The best track of the given type and language (NULL = any) whose kind is
 * in `kinds`: the default-flagged one, else the first. */
static const bs_player_track *find_track(const bs_player_track *tracks, size_t count, bool audio, const char *lang,
                                         unsigned kinds)
{
    const bs_player_track *first = NULL;
    for (size_t i = 0; i < count; i++) {
        const bs_player_track *t = &tracks[i];
        if (t->audio != audio || !(kinds & KIND(bs_track_kind_of(t))) || (lang && !lang_is(t->lang, lang)))
            continue;
        if (t->is_default)
            return t;
        if (!first)
            first = t;
    }
    return first;
}

static const bs_player_track *in_languages(const bs_player_track *tracks, size_t count, const char *const *langs,
                                           size_t nlangs)
{
    const bs_player_track *t;
    for (size_t i = 0; i < nlangs; i++) {
        char lang[BS_LANG_MAX];
        bs_lang_normalize(langs[i], lang);
        if ((t = find_track(tracks, count, true, lang, KIND(BS_TRACK_FULL))))
            return t;
    }
    return NULL;
}

static const bs_player_track *choose_audio(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                           const bs_track_memory *memory, bs_track_choice *c)
{
    const bs_player_track *t;
    if (memory && memory->has_audio) {
        if ((t = find_track(tracks, count, true, memory->audio_lang, KIND(BS_TRACK_FULL)))) {
            c->audio_by = BS_TRACK_BY_MEMORY;
            return t;
        }
        c->audio_memory_missed = true;
    }
    if (prefs && prefs->audio_language_count) {
        if ((t = in_languages(tracks, count, prefs->audio_languages, prefs->audio_language_count))) {
            c->audio_by = BS_TRACK_BY_AUDIO_LANGUAGES;
            return t;
        }
    } else if (prefs) {
        /* No audio_languages: the Household's languages, in order (ticket 49). */
        if ((t = in_languages(tracks, count, prefs->subtitle_languages, prefs->subtitle_language_count))) {
            c->audio_by = BS_TRACK_BY_SUBTITLE_LANGUAGES;
            return t;
        }
    }
    t = find_track(tracks, count, true, NULL, KIND(BS_TRACK_FULL));
    c->audio_by = t ? BS_TRACK_BY_DEFAULT : BS_TRACK_BY_NONE;
    return t;
}

static const bs_player_track *choose_subtitles(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                               const bs_track_memory *memory, const char *audio_lang,
                                               bs_track_choice *c)
{
    const bs_player_track *t;
    if (memory && memory->has_subtitles) {
        c->subtitles_by = BS_TRACK_BY_MEMORY;
        if (memory->sub_kind == BS_TRACK_OFF)
            return NULL;
        if ((t = find_track(tracks, count, false, memory->sub_lang, KIND(memory->sub_kind))))
            return t;
        if (memory->sub_kind != BS_TRACK_FORCED) {
            if ((t = find_track(tracks, count, false, memory->sub_lang, KIND(BS_TRACK_FULL))) ||
                (t = find_track(tracks, count, false, memory->sub_lang, KIND(BS_TRACK_SDH))))
                return t;
        }
        /* Nothing like it in this file: the rules. */
        c->subtitles_memory_missed = true;
    }
    size_t nlangs = prefs ? prefs->subtitle_language_count : 0;
    const char *const *langs = prefs ? prefs->subtitle_languages : NULL;
    bool household = strcmp(audio_lang, "und") == 0 || lang_in_list(audio_lang, langs, nlangs);
    for (size_t i = 0; i < nlangs; i++) {
        char lang[BS_LANG_MAX];
        bs_lang_normalize(langs[i], lang);
        if (!household) {
            if ((t = find_track(tracks, count, false, lang, KIND(BS_TRACK_FULL))) ||
                (t = find_track(tracks, count, false, lang, KIND(BS_TRACK_SDH)))) {
                c->subtitles_by = BS_TRACK_BY_FOREIGN_AUDIO;
                return t;
            }
        }
        if ((t = find_track(tracks, count, false, lang, KIND(BS_TRACK_FORCED)))) {
            c->subtitles_by = BS_TRACK_BY_FORCED;
            return t;
        }
    }
    c->subtitles_by = household ? BS_TRACK_BY_HOUSEHOLD_AUDIO : BS_TRACK_BY_NO_MATCH;
    return NULL;
}

static const bs_player_track *track_by_id(const bs_player_track *tracks, size_t count, bool audio, int64_t id)
{
    for (size_t i = 0; id && i < count; i++)
        if (tracks[i].audio == audio && tracks[i].id == id)
            return &tracks[i];
    return NULL;
}

bs_track_choice bs_track_choose_subtitles(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                          const bs_track_memory *memory, int64_t audio_id)
{
    bs_track_choice c = {.audio_id = audio_id};
    const bs_player_track *audio = track_by_id(tracks, count, true, audio_id);
    bs_lang_normalize(audio ? audio->lang : NULL, c.audio_lang);
    const bs_player_track *sub = choose_subtitles(tracks, count, prefs, memory, c.audio_lang, &c);
    c.subtitle_id = sub ? sub->id : 0;
    return c;
}

bs_track_choice bs_track_choose(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                const bs_track_memory *memory)
{
    bs_track_choice c = {0};
    const bs_player_track *audio = choose_audio(tracks, count, prefs, memory, &c);
    bs_track_choice subs = bs_track_choose_subtitles(tracks, count, prefs, memory, audio ? audio->id : 0);
    c.audio_id = subs.audio_id;
    c.subtitle_id = subs.subtitle_id;
    c.subtitles_by = subs.subtitles_by;
    c.subtitles_memory_missed = subs.subtitles_memory_missed;
    strcpy(c.audio_lang, subs.audio_lang);
    return c;
}

/* "English", "English forced", "Unknown" (und), else the tag. */
static char *track_words(const bs_player_track *t)
{
    char lang[BS_LANG_MAX];
    bs_lang_normalize(t->lang, lang);
    const char *name = strcmp(lang, "und") == 0 ? "Unknown" : bs_lang_name(lang);
    bs_track_kind kind = bs_track_kind_of(t);
    return bs_xasprintf("%s%s", name ? name : lang,
                        kind == BS_TRACK_FORCED ? " forced" : kind == BS_TRACK_SDH ? " SDH" : "");
}

static const char *lang_words(const char *lang)
{
    const char *name = bs_lang_name(lang);
    return strcmp(lang, "und") == 0 ? "undetermined" : name ? name : lang;
}

char *bs_track_describe(const bs_player_track *tracks, size_t count, const bs_track_choice *c)
{
    char *audio;
    const bs_player_track *a = track_by_id(tracks, count, true, c->audio_id);
    if (!a) {
        audio = bs_xstrdup("audio as the Player chose (no track to choose)");
    } else {
        char *words = track_words(a);
        const char *why = c->audio_by == BS_TRACK_BY_MEMORY           ? "remembered"
                          : c->audio_by == BS_TRACK_BY_AUDIO_LANGUAGES ? "rule: audio_languages"
                          : c->audio_by == BS_TRACK_BY_SUBTITLE_LANGUAGES
                              ? "rule: subtitle_languages"
                              : "rule: the file's default";
        audio = bs_xasprintf("audio #%lld %s (%s%s)", (long long)a->id, words, why,
                             c->audio_memory_missed ? "; the remembered language isn't in this file" : "");
        free(words);
    }
    const bs_player_track *s = track_by_id(tracks, count, false, c->subtitle_id);
    char *what = s ? track_words(s) : NULL;
    char *subs_head = s ? bs_xasprintf("subtitles #%lld %s", (long long)s->id, what) : bs_xstrdup("subtitles off");
    char *why;
    switch (c->subtitles_by) {
    case BS_TRACK_BY_MEMORY:
        why = bs_xstrdup("remembered");
        break;
    case BS_TRACK_BY_FORCED:
        why = bs_xasprintf("rule: forced, audio is %s", lang_words(c->audio_lang));
        break;
    case BS_TRACK_BY_FOREIGN_AUDIO:
    case BS_TRACK_BY_HOUSEHOLD_AUDIO:
        why = bs_xasprintf("rule: audio is %s", lang_words(c->audio_lang));
        break;
    default:
        why = bs_xasprintf("rule: audio is %s, none in subtitle_languages", lang_words(c->audio_lang));
        break;
    }
    char *out = bs_xasprintf("%s, %s (%s%s)", audio, subs_head, why,
                             c->subtitles_memory_missed ? "; the remembered choice isn't in this file" : "");
    free(audio);
    free(what);
    free(subs_head);
    free(why);
    return out;
}

/* ---- Picker contents ------------------------------------------------------------ */

typedef struct group {
    const bs_player_track *rep; /* the default-flagged member, else the first */
    bs_track_kind kind;
    char lang[BS_LANG_MAX];
    bool selected;  /* a member plays now */
    bool merged_title; /* a und track carries its title into the label */
    const char *title; /* the first title among the members, NULL = none */
    char *label;
} group;

static const char *safe(const char *s) { return s ? s : ""; }

static char *audio_codec_name(const bs_player_track *t)
{
    const char *c = safe(t->codec), *p = safe(t->codec_profile);
    bool atmos = contains_ci(p, "atmos");
    if (strcmp(c, "truehd") == 0)
        return bs_xstrdup(atmos ? "TrueHD Atmos" : "TrueHD");
    if (strcmp(c, "eac3") == 0)
        return bs_xstrdup(atmos ? "Dolby Digital Plus Atmos" : "Dolby Digital Plus");
    if (strcmp(c, "ac3") == 0)
        return bs_xstrdup("Dolby Digital");
    if (strcmp(c, "dts") == 0) {
        if (contains_ci(p, "dts:x") || contains_ci(p, "dts-x"))
            return bs_xstrdup("DTS:X");
        if (contains_ci(p, "ma"))
            return bs_xstrdup("DTS-HD MA");
        if (contains_ci(p, "hra") || contains_ci(p, "high res"))
            return bs_xstrdup("DTS-HD HRA");
        return bs_xstrdup("DTS");
    }
    if (strcmp(c, "aac") == 0)
        return bs_xstrdup("AAC");
    if (strcmp(c, "flac") == 0)
        return bs_xstrdup("FLAC");
    if (strcmp(c, "opus") == 0)
        return bs_xstrdup("Opus");
    if (strcmp(c, "mp3") == 0)
        return bs_xstrdup("MP3");
    if (strcmp(c, "vorbis") == 0)
        return bs_xstrdup("Vorbis");
    if (strncmp(c, "pcm", 3) == 0)
        return bs_xstrdup("PCM");
    char *up = bs_xstrdup(c);
    for (char *u = up; *u; u++)
        *u = (char)toupper((unsigned char)*u);
    return up;
}

static const char *channel_layout(int ch, char buf[16])
{
    switch (ch) {
    case 0:
        return NULL;
    case 1:
        return "Mono";
    case 2:
        return "Stereo";
    case 3:
        return "2.1";
    case 6:
        return "5.1";
    case 7:
        return "6.1";
    case 8:
        return "7.1";
    default:
        snprintf(buf, 16, "%d ch", ch);
        return buf;
    }
}

char *bs_track_audio_sound(const bs_player_track *t)
{
    char buf[16];
    char *codec = audio_codec_name(t);
    const char *layout = channel_layout(t->channels, buf);
    char *out = layout ? bs_xasprintf("%s %s", codec, layout) : bs_xstrdup(codec);
    free(codec);
    return out;
}

static const char *sub_codec_name(const bs_player_track *t)
{
    const char *c = safe(t->codec);
    if (strcmp(c, "hdmv_pgs_subtitle") == 0)
        return "PGS";
    if (strcmp(c, "subrip") == 0 || strcmp(c, "srt") == 0)
        return "SRT";
    if (strcmp(c, "dvd_subtitle") == 0)
        return "VobSub";
    if (strcmp(c, "ass") == 0 || strcmp(c, "ssa") == 0)
        return "ASS";
    if (strcmp(c, "webvtt") == 0)
        return "WebVTT";
    if (strcmp(c, "mov_text") == 0)
        return "Text";
    return c[0] ? c : NULL;
}

static bool has_title(const bs_player_track *t) { return t->title && t->title[0]; }

/* Does `a` look the same as `b` in the picker? Same language, kind and
 * codec (and for audio the channels and profile), and not two different
 * titles ("Signs & Songs" and "Full Subtitles" are two entries, PB-7),
 * and not a title naming a purpose beside a different or no title (an
 * untitled film track and "Audio Description", ticket 28). Tracks of
 * undetermined language only merge when they carry the same title. */
static bool looks_alike(const group *a, const bs_player_track *bt, bs_track_kind bkind, const char *blang)
{
    const bs_player_track *at = a->rep;
    if (a->kind != bkind || strcmp(a->lang, blang) != 0 || strcmp(safe(at->codec), safe(bt->codec)) != 0)
        return false;
    bool same_title = a->title && has_title(bt) && strcmp(a->title, bt->title) == 0;
    if (a->title && has_title(bt) && !same_title)
        return false;
    if (!same_title && (bs_track_title_has_purpose(a->title) || bs_track_title_has_purpose(bt->title)))
        return false;
    if (strcmp(blang, "und") == 0 && (!at->title || !bt->title || strcmp(at->title, bt->title) != 0))
        return false;
    if (at->audio && (at->channels != bt->channels ||
                      contains_ci(at->codec_profile, "atmos") != contains_ci(bt->codec_profile, "atmos") ||
                      strcmp(safe(at->codec_profile), safe(bt->codec_profile)) != 0))
        return false;
    return true;
}

static char *join(char *a, const char *sep, const char *b)
{
    char *r = bs_xasprintf("%s%s%s", a, sep, b);
    free(a);
    return r;
}

/* The label, before duplicates are told apart. `unknown_n` numbers the
 * undetermined-language tracks with no title (1-based, 0 = not one). */
static char *label_for(const group *g, int unknown_n)
{
    const bs_player_track *t = g->rep;
    bool und = strcmp(g->lang, "und") == 0;
    const char *name = und ? NULL : bs_lang_name(g->lang);
    char *label;
    if (und && t->title && t->title[0] && g->kind != BS_TRACK_COMMENTARY)
        label = bs_xstrdup(t->title);
    else if (und && g->kind == BS_TRACK_COMMENTARY)
        label = bs_xstrdup("Commentary");
    else if (und)
        label = bs_xasprintf("Unknown %d", unknown_n);
    else
        label = bs_xstrdup(name ? name : g->lang);
    if (g->kind == BS_TRACK_COMMENTARY && !und)
        label = join(label, " · ", "Commentary");
    if (t->audio) {
        char *codec = audio_codec_name(t);
        char buf[16];
        const char *layout = channel_layout(t->channels, buf);
        if (codec[0])
            label = join(label, " · ", codec);
        if (layout) {
            char *tail = bs_xasprintf("%s%s", codec[0] ? " " : " · ", layout);
            label = join(label, "", tail);
            free(tail);
        }
        free(codec);
    } else if (g->kind == BS_TRACK_SDH) {
        label = join(label, " ", "(SDH)");
    } else if (g->kind == BS_TRACK_FORCED) {
        label = join(label, " ", "(forced)");
    } else if (g->kind == BS_TRACK_COMMENTARY && und) {
        /* already "Commentary" */
    }
    return label;
}

/* A track entry is marked selected when its track plays and Auto isn't
 * the selected entry; chosen when that is the remembered pick. */
static void entry_from(bs_track_entry *e, const group *g, char *label, const bs_track_auto *autos)
{
    bool selected = g->selected && !(autos && autos->following);
    *e = (bs_track_entry){.label = label, .track_id = g->rep->id, .selected = selected, .kind = g->kind,
                          .chosen = selected && autos && autos->chosen};
    strcpy(e->lang, g->lang);
}

/* "Auto (English · DTS 5.1)", "Auto (Off)"; "English (forced)" reads
 * "English forced" inside it. NULL inner: just "Auto". */
static char *auto_label(const char *inner)
{
    if (!inner)
        return bs_xstrdup("Auto");
    char *flat = bs_xstrdup(inner);
    static const char *const marks[][2] = {{" (forced)", " forced"}, {" (SDH)", " SDH"}};
    for (size_t m = 0; m < 2; m++) {
        char *at = strstr(flat, marks[m][0]);
        if (!at)
            continue;
        size_t from = strlen(marks[m][0]), to = strlen(marks[m][1]);
        memcpy(at, marks[m][1], to);
        memmove(at + to, at + from, strlen(at + from) + 1);
    }
    char *label = bs_xasprintf("Auto (%s)", flat);
    free(flat);
    return label;
}

void bs_track_menu_build(const bs_player_track *tracks, size_t count, bool audio, const bs_track_prefs *prefs,
                         int64_t current_id, bool expanded, const bs_track_auto *autos, bs_track_menu *out)
{
    *out = (bs_track_menu){0};
    group *groups = bs_xcalloc(count ? count : 1, sizeof *groups);
    size_t ng = 0;
    long auto_group = -1; /* the group of the track Auto resolves to */
    for (size_t i = 0; i < count; i++) {
        const bs_player_track *t = &tracks[i];
        if (t->audio != audio)
            continue;
        bs_track_kind kind = bs_track_kind_of(t);
        char lang[BS_LANG_MAX];
        bs_lang_normalize(t->lang, lang);
        group *g = NULL;
        for (size_t k = 0; k < ng && !g; k++)
            if (looks_alike(&groups[k], t, kind, lang))
                g = &groups[k];
        if (!g) {
            g = &groups[ng++];
            g->rep = t;
            g->kind = kind;
            strcpy(g->lang, lang);
        } else if (t->is_default && !g->rep->is_default) {
            g->rep = t;
        }
        if (!g->title && has_title(t))
            g->title = t->title;
        if (t->id == current_id)
            g->selected = true;
        if (autos && autos->resolves_to && t->id == autos->resolves_to)
            auto_group = (long)(g - groups);
    }

    /* Labels: numbering the nameless unknowns, then telling look-alikes apart. */
    int unknown_n = 0;
    for (size_t k = 0; k < ng; k++) {
        bool nameless = strcmp(groups[k].lang, "und") == 0 && groups[k].kind != BS_TRACK_COMMENTARY &&
                        !(groups[k].rep->title && groups[k].rep->title[0]);
        groups[k].label = label_for(&groups[k], nameless ? ++unknown_n : 0);
    }
    /* Look-alikes with different titles show the title (PB-7). A und
     * track's title is already its label. */
    bool *dup = bs_xcalloc(ng ? ng : 1, sizeof *dup);
    for (size_t k = 0; k < ng; k++) {
        const char *title = has_title(groups[k].rep) ? groups[k].rep->title : NULL;
        bool title_is_label = strcmp(groups[k].lang, "und") == 0 && groups[k].kind != BS_TRACK_COMMENTARY;
        for (size_t j = 0; title && !title_is_label && j < ng; j++) {
            const bs_player_track *other = groups[j].rep;
            dup[k] |= j != k && strcmp(groups[j].label, groups[k].label) == 0 &&
                      !(has_title(other) && strcmp(other->title, title) == 0);
        }
    }
    for (size_t k = 0; k < ng; k++)
        if (dup[k])
            groups[k].label = join(groups[k].label, " · ", groups[k].rep->title);
    memset(dup, 0, ng * sizeof *dup);
    for (size_t k = 0; k < ng; k++)
        for (size_t j = 0; j < ng; j++)
            dup[k] |= j != k && strcmp(groups[j].label, groups[k].label) == 0;
    for (size_t k = 0; k < ng; k++) {
        /* Look-alike subtitles of different codecs show the codec. */
        const char *codec = audio || !dup[k] ? NULL : sub_codec_name(groups[k].rep);
        if (codec)
            groups[k].label = join(groups[k].label, " · ", codec);
    }
    free(dup);
    /* A last pass for what the codec didn't separate: count every label
     * first, then rename (PB-10). */
    size_t *nth = bs_xcalloc(ng ? ng : 1, sizeof *nth), *total = bs_xcalloc(ng ? ng : 1, sizeof *total);
    for (size_t k = 0; k < ng; k++) {
        nth[k] = 1;
        for (size_t j = 0; j < ng; j++) {
            if (strcmp(groups[j].label, groups[k].label) == 0) {
                total[k]++;
                if (j < k)
                    nth[k]++;
            }
        }
    }
    for (size_t k = 0; k < ng; k++) {
        if (total[k] > 1) {
            char *numbered = bs_xasprintf("%s (%zu)", groups[k].label, nth[k]);
            free(groups[k].label);
            groups[k].label = numbered;
        }
    }
    free(nth);
    free(total);

    const char *const *langs = NULL;
    size_t nlangs = 0;
    if (prefs) {
        if (audio && prefs->audio_language_count) {
            langs = prefs->audio_languages;
            nlangs = prefs->audio_language_count;
        } else {
            langs = prefs->subtitle_languages;
            nlangs = prefs->subtitle_language_count;
        }
    }

    out->entries = bs_xcalloc(ng + 3, sizeof *out->entries);
    if (autos) {
        const char *inner = auto_group >= 0 ? groups[auto_group].label : audio ? NULL : "Off";
        out->entries[out->count++] = (bs_track_entry){.label = auto_label(inner), .is_auto = true,
                                                      .selected = autos->following,
                                                      .kind = audio ? BS_TRACK_FULL : BS_TRACK_OFF};
    }
    if (!audio) {
        bool off_selected = current_id == 0 && !(autos && autos->following);
        bs_track_entry *off = &out->entries[out->count++];
        *off = (bs_track_entry){.label = bs_xstrdup("Off"), .off = true, .selected = off_selected,
                                .chosen = off_selected && autos && autos->chosen, .kind = BS_TRACK_OFF};
    }
    bool *preferred = bs_xcalloc(ng ? ng : 1, sizeof *preferred);
    bool any_rest = false;
    for (size_t k = 0; k < ng; k++) {
        preferred[k] = groups[k].selected || strcmp(groups[k].lang, "und") == 0 ||
                       lang_in_list(groups[k].lang, langs, nlangs);
        any_rest |= !preferred[k];
    }
    /* Preferred languages in the configured order, each language's tracks in file order. */
    for (size_t pass = 0; pass <= nlangs; pass++) {
        for (size_t k = 0; k < ng; k++) {
            if (!preferred[k])
                continue;
            bool in_pass;
            if (pass < nlangs)
                in_pass = lang_is(langs[pass], groups[k].lang);
            else { /* what no configured language claimed: und, and what is playing */
                in_pass = true;
                for (size_t l = 0; l < nlangs; l++)
                    if (lang_is(langs[l], groups[k].lang))
                        in_pass = false;
            }
            if (in_pass && pass < nlangs) {
                /* a language listed twice is placed once, at its first mention */
                for (size_t l = 0; l < pass; l++)
                    if (lang_is(langs[l], groups[k].lang))
                        in_pass = false;
            }
            if (in_pass)
                entry_from(&out->entries[out->count++], &groups[k], bs_xstrdup(groups[k].label), autos);
        }
    }
    if (any_rest && !expanded) {
        out->entries[out->count++] = (bs_track_entry){.label = bs_xstrdup("More languages…"), .more = true};
    } else if (any_rest) {
        for (size_t k = 0; k < ng; k++)
            if (!preferred[k])
                entry_from(&out->entries[out->count++], &groups[k], bs_xstrdup(groups[k].label), autos);
    }
    for (size_t k = 0; k < ng; k++)
        free(groups[k].label);
    free(preferred);
    free(groups);
}

void bs_track_menu_free(bs_track_menu *menu)
{
    for (size_t i = 0; i < menu->count; i++)
        free(menu->entries[i].label);
    free(menu->entries);
    *menu = (bs_track_menu){0};
}
