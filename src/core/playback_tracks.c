/*
 * Track selection and pickers (ticket 13), part of the Playback Controller.
 *
 * The Player reports the file's audio and subtitle tracks (BS_PLAYER_TRACK_LIST)
 * and the first frame (BS_PLAYER_LOADED); whichever comes second, the choice
 * of core/track_rules.h is applied once, still paused, before the hold or the
 * start (playback_switch.c). The Household changing a track in a picker
 * applies it and remembers it in state.db for the Movie or the Series, as
 * language + kind (ADR 0009: nothing here reads catalog.db).
 */
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/library.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/playback_internal.h"
#include "core/store/state.h"
#include "core/util.h"

static bool running(const bs_playback *p)
{
    return p->active && (p->phase == BS_PLAYBACK_PLAYING || p->phase == BS_PLAYBACK_PAUSED);
}

/* ---- The track list ------------------------------------------------------------- */

static char *dup_or_null(const char *s) { return s ? bs_xstrdup(s) : NULL; }

void bs_pb_tracks_free(bs_playback *p)
{
    for (size_t i = 0; i < p->track_count; i++) {
        free((char *)p->tracks[i].lang);
        free((char *)p->tracks[i].title);
        free((char *)p->tracks[i].codec);
        free((char *)p->tracks[i].codec_profile);
    }
    free(p->tracks);
    p->tracks = NULL;
    p->track_count = 0;
}

static void set_tracks(bs_playback *p, const bs_player_event *e)
{
    bs_pb_tracks_free(p);
    p->tracks = bs_xcalloc(e->track_count ? e->track_count : 1, sizeof *p->tracks);
    for (size_t i = 0; i < e->track_count; i++) {
        bs_player_track t = e->tracks[i];
        t.lang = dup_or_null(t.lang);
        t.title = dup_or_null(t.title);
        t.codec = dup_or_null(t.codec);
        t.codec_profile = dup_or_null(t.codec_profile);
        p->tracks[i] = t;
    }
    p->track_count = e->track_count;
    p->tracks_known = true;
}

/* ---- Choosing and remembering --------------------------------------------------- */

/* What choices are remembered under: the Series for an Episode, else the
 * Movie. Episode keys are "tvdb:<series>:..." (library.h). */
static char *scope_key(const bs_playback *p)
{
    char *series = bs_library_series_key_of(p->key);
    return series ? series : bs_xstrdup(p->key);
}

static bs_track_prefs prefs_of(const bs_core *core)
{
    const bs_config *config = bs_core_config(core);
    return (bs_track_prefs){
        .audio_languages = (const char *const *)config->playback.audio_languages.items,
        .audio_language_count = config->playback.audio_languages.count,
        .subtitle_languages = (const char *const *)config->playback.subtitle_languages.items,
        .subtitle_language_count = config->playback.subtitle_languages.count,
    };
}

static void apply(bs_core *core, bs_playback *p)
{
    const bs_player_port *player = bs_core_ports(core)->player;
    bs_track_prefs prefs = prefs_of(core);
    char *scope = scope_key(p);
    bs_track_memory memory;
    bool remembered = bs_state_track_memory(bs_core_library_db(core), scope, &memory);
    free(scope);
    bs_track_choice choice = bs_track_choose(p->tracks, p->track_count, &prefs, remembered ? &memory : NULL);
    p->tracks_applied = true;
    p->cur_audio = choice.audio_id;
    p->cur_subtitles = choice.subtitle_id;
    if (!choice.audio_id) {
        /* No opinion: what the Player picked stays. */
        for (size_t i = 0; i < p->track_count; i++)
            if (p->tracks[i].audio && p->tracks[i].selected)
                p->cur_audio = p->tracks[i].id;
    }
    BS_LOG_I("playback", "tracks of %s: audio %lld, subtitles %lld%s", p->key, (long long)choice.audio_id,
             (long long)choice.subtitle_id, remembered ? " (remembered choices)" : "");
    if (!player)
        return;
    if (choice.audio_id && player->set_audio_track)
        player->set_audio_track(player->self, choice.audio_id);
    if (player->set_subtitle_track)
        player->set_subtitle_track(player->self, choice.subtitle_id);
}

void bs_pb_tracks_on_loaded(bs_core *core, bs_playback *p)
{
    if (p->tracks_known && !p->tracks_applied)
        apply(core, p);
}

bool bs_pb_tracks_on_list(bs_core *core, bs_playback *p, const bs_player_event *e)
{
    set_tracks(p, e);
    if (p->loaded && !p->tracks_applied)
        apply(core, p); /* the list came after the first frame */
    return true;
}

void bs_playback_pick_track(bs_core *core, bs_playback *p, bool audio, const bs_track_entry *entry)
{
    if (!running(p) || entry->more)
        return;
    const bs_player_port *player = bs_core_ports(core)->player;
    char *scope = scope_key(p);
    char *error = NULL;
    bool remember = entry->kind != BS_TRACK_COMMENTARY; /* a commentary is for this time only */
    if (audio) {
        player->set_audio_track(player->self, entry->track_id);
        p->cur_audio = entry->track_id;
        if (remember && !bs_state_remember_audio(bs_core_library_db(core), scope, entry->lang, &error))
            BS_LOG_E("playback", "%s", error);
    } else {
        int64_t id = entry->off ? 0 : entry->track_id;
        player->set_subtitle_track(player->self, id);
        p->cur_subtitles = id;
        if (remember && !bs_state_remember_subtitles(bs_core_library_db(core), scope, entry->off ? "" : entry->lang,
                                                     entry->off ? BS_TRACK_OFF : entry->kind, &error))
            BS_LOG_E("playback", "%s", error);
    }
    free(error);
    BS_LOG_I("playback", "%s: %s -> %s", scope, audio ? "audio" : "subtitles", entry->label);
    free(scope);
}

/* ---- The pickers ---------------------------------------------------------------- */

void bs_playback_track_menu(const bs_core *core, const bs_playback *p, bool audio, bool expanded, bs_track_menu *out)
{
    bs_track_prefs prefs = prefs_of(core);
    bs_track_menu_build(p->tracks, p->track_count, audio, &prefs, audio ? p->cur_audio : p->cur_subtitles, expanded,
                        out);
}

void bs_playback_open_track_picker(bs_core *core, bs_playback *p, unsigned sections)
{
    if (!running(p) || !p->tracks_known || bs_core_overlay_on_top(core))
        return;
    bs_core_push_screen(core, BS_SCREEN_track_picker, &(bs_track_picker_params){.sections = sections});
}

void bs_pb_tracks_close_picker(bs_core *core)
{
    if (bs_core_screen_depth(core) && bs_core_top_kind(core) == BS_SCREEN_track_picker)
        bs_core_pop_screen(core);
}
