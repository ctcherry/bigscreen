/*
 * Track Rules (spec module 12, Tracks): pure decisions about audio and
 * subtitle tracks, from the track list the Player reported, the config's
 * language lists and the choices remembered for the Movie or Series. No
 * ports, no stores, no clock; the Playback Controller (playback_tracks.c)
 * feeds it and acts on the answers.
 *
 * The decision table is wayfinder 16's:
 *   Audio      the remembered language, else a configured audio_languages
 *              language, else the default-flagged track, else the first.
 *              Never a commentary track.
 *   Subtitles  the remembered choice (language + kind, or off), else off
 *              except the forced ones (flag, or "forced"/"foreign" in the
 *              title) in the Household's language (subtitle_languages);
 *              when the chosen audio isn't in the Household's language, the
 *              full subtitles in it, full preferred over SDH. Audio tagged
 *              "und" counts as the Household's language.
 * A remembered choice is a language plus a kind, never a track id: the same
 * choice finds its track in another file.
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

/* The track's kind: commentary (title), forced (flag, or "forced"/"foreign"
 * in the title), SDH (flag, or SDH/CC in the title), else full. */
bs_track_kind bs_track_kind_of(const bs_player_track *track);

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

/* Track ids; 0 = none (audio: no opinion, leave the Player's; subtitles:
 * off). */
typedef struct bs_track_choice {
    int64_t audio_id;
    int64_t subtitle_id;
} bs_track_choice;

/* The tracks to play with, by the table above. `memory` may be NULL. */
bs_track_choice bs_track_choose(const bs_player_track *tracks, size_t count, const bs_track_prefs *prefs,
                                const bs_track_memory *memory);

/* ---- Picker contents ---------------------------------------------------------- */

typedef struct bs_track_entry {
    char *label;      /* "English · TrueHD Atmos 7.1", "Off", "More languages…" */
    int64_t track_id; /* the track to play (of a merged group, the default one); 0 for Off and More */
    bool off;         /* subtitles: "Off" */
    bool more;        /* "More languages…": expands the list */
    bool selected;    /* what is playing now */
    bs_track_kind kind;
    char lang[BS_LANG_MAX]; /* normalized; for what to remember */
} bs_track_entry;

typedef struct bs_track_menu {
    bs_track_entry *entries;
    size_t count;
} bs_track_menu;

/* The picker for the audio or the subtitle tracks: "Off" first (subtitles),
 * then the preferred languages (the config's, else the Household's; "und";
 * and whatever is playing), then "More languages…", or, once `expanded`, the
 * rest. Identical-looking tracks (same language, kind and codec) are one
 * entry. `current_id` is the track playing (0 = none/off). */
void bs_track_menu_build(const bs_player_track *tracks, size_t count, bool audio, const bs_track_prefs *prefs,
                         int64_t current_id, bool expanded, bs_track_menu *out);
void bs_track_menu_free(bs_track_menu *menu);

#endif
