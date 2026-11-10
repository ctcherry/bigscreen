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

bs_track_kind bs_track_kind_of(const bs_player_track *t)
{
    if (contains_ci(t->title, "commentary"))
        return BS_TRACK_COMMENTARY;
    if (t->audio)
        return BS_TRACK_FULL;
    if (t->forced || contains_ci(t->title, "forced") || contains_ci(t->title, "foreign"))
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

static const bs_player_track *choose_audio(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                           const bs_track_memory *memory)
{
    const bs_player_track *t;
    if (memory && memory->has_audio && (t = find_track(tracks, count, true, memory->audio_lang, KIND(BS_TRACK_FULL))))
        return t;
    for (size_t i = 0; prefs && i < prefs->audio_language_count; i++) {
        char lang[BS_LANG_MAX];
        bs_lang_normalize(prefs->audio_languages[i], lang);
        if ((t = find_track(tracks, count, true, lang, KIND(BS_TRACK_FULL))))
            return t;
    }
    return find_track(tracks, count, true, NULL, KIND(BS_TRACK_FULL));
}

static const bs_player_track *choose_subtitles(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                               const bs_track_memory *memory, const char *audio_lang)
{
    const bs_player_track *t;
    if (memory && memory->has_subtitles) {
        if (memory->sub_kind == BS_TRACK_OFF)
            return NULL;
        if ((t = find_track(tracks, count, false, memory->sub_lang, KIND(memory->sub_kind))))
            return t;
        if (memory->sub_kind != BS_TRACK_FORCED) {
            if ((t = find_track(tracks, count, false, memory->sub_lang, KIND(BS_TRACK_FULL))) ||
                (t = find_track(tracks, count, false, memory->sub_lang, KIND(BS_TRACK_SDH))))
                return t;
        }
        /* Nothing like it in this file: the defaults. */
    }
    size_t nlangs = prefs ? prefs->subtitle_language_count : 0;
    const char *const *langs = prefs ? prefs->subtitle_languages : NULL;
    bool household = strcmp(audio_lang, "und") == 0 || lang_in_list(audio_lang, langs, nlangs);
    for (size_t i = 0; i < nlangs; i++) {
        char lang[BS_LANG_MAX];
        bs_lang_normalize(langs[i], lang);
        if (!household) {
            if ((t = find_track(tracks, count, false, lang, KIND(BS_TRACK_FULL))) ||
                (t = find_track(tracks, count, false, lang, KIND(BS_TRACK_SDH))))
                return t;
        }
        if ((t = find_track(tracks, count, false, lang, KIND(BS_TRACK_FORCED))))
            return t;
    }
    return NULL;
}

bs_track_choice bs_track_choose(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                const bs_track_memory *memory)
{
    bs_track_choice choice = {0};
    const bs_player_track *audio = choose_audio(tracks, count, prefs, memory);
    char audio_lang[BS_LANG_MAX] = "und";
    if (audio) {
        choice.audio_id = audio->id;
        bs_lang_normalize(audio->lang, audio_lang);
    }
    const bs_player_track *sub = choose_subtitles(tracks, count, prefs, memory, audio_lang);
    if (sub)
        choice.subtitle_id = sub->id;
    return choice;
}

/* ---- Picker contents ------------------------------------------------------------ */

typedef struct group {
    const bs_player_track *rep; /* the default-flagged member, else the first */
    bs_track_kind kind;
    char lang[BS_LANG_MAX];
    bool selected;
    bool merged_title; /* a und track carries its title into the label */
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

/* Does `a` look the same as `b` in the picker? Same language, kind and
 * codec (and for audio the channels and profile). Tracks of undetermined
 * language only merge when they carry the same title. */
static bool looks_alike(const group *a, const bs_player_track *bt, bs_track_kind bkind, const char *blang)
{
    const bs_player_track *at = a->rep;
    if (a->kind != bkind || strcmp(a->lang, blang) != 0 || strcmp(safe(at->codec), safe(bt->codec)) != 0)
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

static void entry_from(bs_track_entry *e, const group *g, char *label)
{
    *e = (bs_track_entry){.label = label, .track_id = g->rep->id, .selected = g->selected, .kind = g->kind};
    strcpy(e->lang, g->lang);
}

void bs_track_menu_build(const bs_player_track *tracks, size_t count, bool audio, const bs_track_prefs *prefs,
                         int64_t current_id, bool expanded, bs_track_menu *out)
{
    *out = (bs_track_menu){0};
    group *groups = bs_xcalloc(count ? count : 1, sizeof *groups);
    size_t ng = 0;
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
        if (t->id == current_id)
            g->selected = true;
    }

    /* Labels: numbering the nameless unknowns, then telling look-alikes apart. */
    int unknown_n = 0;
    for (size_t k = 0; k < ng; k++) {
        bool nameless = strcmp(groups[k].lang, "und") == 0 && groups[k].kind != BS_TRACK_COMMENTARY &&
                        !(groups[k].rep->title && groups[k].rep->title[0]);
        groups[k].label = label_for(&groups[k], nameless ? ++unknown_n : 0);
    }
    bool *dup = bs_xcalloc(ng ? ng : 1, sizeof *dup);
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
    /* A second pass for what the codec didn't separate. */
    for (size_t k = 0; k < ng; k++) {
        size_t nth = 1, total = 0;
        for (size_t j = 0; j < ng; j++) {
            if (strcmp(groups[j].label, groups[k].label) == 0) {
                total++;
                if (j < k)
                    nth++;
            }
        }
        if (total > 1) {
            char *numbered = bs_xasprintf("%s (%zu)", groups[k].label, nth);
            free(groups[k].label);
            groups[k].label = numbered;
        }
    }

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

    out->entries = bs_xcalloc(ng + 2, sizeof *out->entries);
    if (!audio) {
        bs_track_entry *off = &out->entries[out->count++];
        *off = (bs_track_entry){.label = bs_xstrdup("Off"), .off = true, .selected = current_id == 0,
                                .kind = BS_TRACK_OFF};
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
                entry_from(&out->entries[out->count++], &groups[k], bs_xstrdup(groups[k].label));
        }
    }
    if (any_rest && !expanded) {
        out->entries[out->count++] = (bs_track_entry){.label = bs_xstrdup("More languages…"), .more = true};
    } else if (any_rest) {
        for (size_t k = 0; k < ng; k++)
            if (!preferred[k])
                entry_from(&out->entries[out->count++], &groups[k], bs_xstrdup(groups[k].label));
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
