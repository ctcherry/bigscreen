/*
 * Track Rules (spec module 12, Tracks): pure decisions about audio and
 * subtitle tracks, from the track list the Player reported, the config's
 * language lists and the choices remembered for the Movie or Series. No
 * ports, no stores, no clock; the Playback Controller (playback_tracks.c)
 * feeds it and acts on the answers.
 *
 * The decision table is wayfinder 16's, with tickets 49, 50 and 53:
 *   Audio      the remembered language, else a configured audio_languages
 *              language, else (audio_languages empty) a subtitle_languages
 *              language in its order, else the default-flagged track, else
 *              the first. Never a commentary track.
 *   Subtitles  the remembered choice (language + kind, or off), else off
 *              except the forced ones (flag, or "forced"/"foreign" in the
 *              title) in the Household's language (subtitle_languages);
 *              when the chosen audio isn't in the Household's language, the
 *              full subtitles in it, full preferred over SDH. Audio tagged
 *              "und" counts as the Household's language.
 * A remembered choice is a language plus a kind, never a track id: the same
 * choice finds its track in another file. Only the Household's explicit
 * picks are remembered, audio and subtitles each on its own; with nothing
 * remembered for a kind it is "Auto" and follows the rules (ticket 50).
 */
#ifndef BS_TRACK_RULES_H
#define BS_TRACK_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/ports.h"

typedef enum bs_track_kind {
    BS_TRACK_FULL,
    BS_TRACK_SDH,
    BS_TRACK_FORCED,
    BS_TRACK_COMMENTARY,
    BS_TRACK_OFF, /* subtitles only: a remembered "no subtitles" */
} bs_track_kind;

/* "full", "sdh", "forced", "commentary", "off", as stored in state.db. */
const char *bs_track_kind_name(bs_track_kind kind);
bool bs_track_kind_parse(const char *name, bs_track_kind *out);

#define BS_LANG_MAX 12

/* A language tag in one canonical form: lower case, the two-letter code when
 * one is known ("eng", "en" and "ENG" all give "en"), "und" for none or
 * undetermined, else the tag as given. */
void bs_lang_normalize(const char *tag, char out[BS_LANG_MAX]);
/* "English" for "en" (or "eng"); NULL when the language isn't known. */
const char *bs_lang_name(const char *tag);

/* The track's kind: commentary (title), forced (flag, "forced" as a word
 * not after "non"/"not", or "foreign" in the title), SDH (flag, or SDH/CC
 * in the title), else full. */
bs_track_kind bs_track_kind_of(const bs_player_track *track);

/* Does the title name what the track is for, not just what the label says?
 * One of the purpose words as a whole word, any case: commentary,
 * description, described, AD, signs, songs, SDH, hearing impaired, karaoke,
 * isolated, score, director's (either apostrophe), directors. "English",
 * "Main" or "English 5.1" don't (ticket 28). NULL: no. */
bool bs_track_title_has_purpose(const char *title);

typedef struct bs_track_prefs {
    const char *const *audio_languages;
    size_t audio_language_count;
    const char *const *subtitle_languages; /* the Household's languages */
    size_t subtitle_language_count;
} bs_track_prefs;

/* What is remembered for a Movie or Series. */
typedef struct bs_track_memory {
    bool has_audio;
    char audio_lang[BS_LANG_MAX];
    bool has_subtitles;
    char sub_lang[BS_LANG_MAX]; /* empty with BS_TRACK_OFF */
    bs_track_kind sub_kind;     /* FULL, SDH, FORCED or OFF */
} bs_track_memory;

/* Why a track was chosen (for the log). */
typedef enum bs_track_reason {
    BS_TRACK_BY_NONE,            /* audio: nothing to choose, the Player keeps its own */
    BS_TRACK_BY_MEMORY,          /* the remembered pick */
    BS_TRACK_BY_AUDIO_LANGUAGES, /* audio: an audio_languages language */
    BS_TRACK_BY_SUBTITLE_LANGUAGES, /* audio: audio_languages empty, a subtitle_languages one (ticket 49) */
    BS_TRACK_BY_DEFAULT,         /* audio: the default-flagged track, else the first */
    BS_TRACK_BY_FORCED,          /* subtitles: forced, in the Household's language */
    BS_TRACK_BY_FOREIGN_AUDIO,   /* subtitles: full, the audio is in another language */
    BS_TRACK_BY_HOUSEHOLD_AUDIO, /* subtitles: off, the audio is the Household's */
    BS_TRACK_BY_NO_MATCH,        /* subtitles: off, foreign audio but none in the Household's languages */
} bs_track_reason;

/* Track ids; 0 = none (audio: no opinion, leave the Player's; subtitles:
 * off). */
typedef struct bs_track_choice {
    int64_t audio_id;
    int64_t subtitle_id;
    bs_track_reason audio_by;
    bs_track_reason subtitles_by;
    char audio_lang[BS_LANG_MAX];  /* the audio's language the subtitle rule used ("und" for none) */
    bool audio_memory_missed;      /* a remembered audio language this file doesn't have */
    bool subtitles_memory_missed;  /* likewise for the subtitles */
} bs_track_choice;

/* The tracks to play with, by the table above. `memory` may be NULL. */
bs_track_choice bs_track_choose(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                const bs_track_memory *memory);
/* The subtitles alone, for the audio track `audio_id` playing (0 = none:
 * counts as "und"), e.g. after the audio changed. `memory` may be NULL.
 * The result's audio_id is `audio_id`. */
bs_track_choice bs_track_choose_subtitles(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                          const bs_track_memory *memory, int64_t audio_id);
/* The log's account of a choice: "audio #2 English (remembered),
 * subtitles off (rule: audio is English)". Free it. */
char *bs_track_describe(const bs_player_track *tracks, size_t count, const bs_track_choice *choice);
/* An audio track's sound as the pickers name it: "TrueHD Atmos 7.1",
 * "Dolby Digital 5.1", "AAC Stereo". Free it. */
char *bs_track_audio_sound(const bs_player_track *track);

/* ---- Picker contents ---------------------------------------------------------- */

typedef struct bs_track_entry {
    char *label;      /* "English · TrueHD Atmos 7.1", "Off", "More languages…", "Auto (Off)" */
    int64_t track_id; /* the track to play (of a merged group, the default one); 0 for Off, More and Auto */
    bool off;         /* subtitles: "Off" */
    bool more;        /* "More languages…": expands the list */
    bool selected;    /* what is playing now: Auto while the kind follows the rules */
    bs_track_kind kind;
    char lang[BS_LANG_MAX]; /* normalized; for what to remember */
    /* Ticket 50: */
    bool is_auto;     /* "Auto (…)": forget the pick, follow the rules */
    bool chosen;      /* selected, and it is the Household's remembered pick */
} bs_track_entry;

typedef struct bs_track_menu {
    bs_track_entry *entries;
    size_t count;
} bs_track_menu;

/* The Auto entry of a picker (ticket 50). */
typedef struct bs_track_auto {
    bool following;      /* the kind follows the rules now: Auto is the selected entry */
    bool chosen;         /* else: the playing track is the Household's remembered pick */
    int64_t resolves_to; /* the track the rules choose now (0 = none, or subtitles off) */
} bs_track_auto;

/* The picker for the audio or the subtitle tracks: "Auto (…)" first, naming
 * what the rules choose (with `autos`; NULL leaves it out), then "Off"
 * (subtitles), then the preferred languages (the config's, else the
 * Household's; "und"; and whatever is playing), then "More languages…", or,
 * once `expanded`, the rest. Identical-looking tracks (same language, kind
 * and codec, not two different titles, and no title naming a purpose
 * beside a different or no title) are one entry; where only the
 * title tells two entries apart it is in the label ("English · Full
 * Subtitles"), else the subtitle codec, else a number ("(1)", "(2)").
 * `current_id` is the track playing (0 = none/off). */
void bs_track_menu_build(const bs_player_track *tracks, size_t count, bool audio, const bs_track_prefs *prefs,
                         int64_t current_id, bool expanded, const bs_track_auto *autos, bs_track_menu *out);
void bs_track_menu_free(bs_track_menu *menu);

#endif
