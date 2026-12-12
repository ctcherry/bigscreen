/*
 * Track selection and pickers (ticket 13), part of the Playback Controller.
 *
 * The Player reports the file's audio and subtitle tracks (BS_PLAYER_TRACK_LIST)
 * and the first frame (BS_PLAYER_LOADED); whichever comes second, the choice
 * of core/track_rules.h is applied once, still paused, before the hold or the
 * start (playback_switch.c). The Household changing a track in a picker
 * applies it and remembers it in state.db for the Movie or the Series, as
 * language + kind (ADR 0009: nothing here reads catalog.db).
 *
 * Ticket 50: each kind is Auto until the Household picks a track of it,
 * and only such a pick is remembered, audio and subtitles apart. Picking
 * "Auto" forgets the pick and applies the rules again. While the subtitles
 * are Auto, an audio change runs the subtitle rule again for the new
 * audio's language.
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

/* Episode keys are "tvdb:<series>:..." (library.h). */
char *bs_pb_scope_key(const bs_playback *p)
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

static bool memory_of(bs_core *core, const bs_playback *p, bs_track_memory *out)
{
    char *scope = bs_pb_scope_key(p);
    bool found = bs_state_track_memory(bs_core_library_db(core), scope, out);
    free(scope);
    return found;
}

static void play_audio(bs_core *core, bs_playback *p, int64_t id)
{
    const bs_player_port *player = bs_core_ports(core)->player;
    p->cur_audio = id;
    if (player && player->set_audio_track)
        player->set_audio_track(player->self, id);
}

static void play_subtitles(bs_core *core, bs_playback *p, int64_t id)
{
    const bs_player_port *player = bs_core_ports(core)->player;
    p->cur_subtitles = id;
    if (player && player->set_subtitle_track)
        player->set_subtitle_track(player->self, id);
}

static void apply(bs_core *core, bs_playback *p)
{
    bs_track_prefs prefs = prefs_of(core);
    bs_track_memory memory;
    bool remembered = memory_of(core, p, &memory);
    bs_track_choice choice = bs_track_choose(p->tracks, p->track_count, &prefs, remembered ? &memory : NULL);
    p->tracks_applied = true;
    p->audio_chosen = choice.audio_by == BS_TRACK_BY_MEMORY;
    p->audio_auto = !p->audio_chosen;
    p->subtitles_chosen = choice.subtitles_by == BS_TRACK_BY_MEMORY;
    p->subtitles_auto = !p->subtitles_chosen;
    char *told = bs_track_describe(p->tracks, p->track_count, &choice);
    BS_LOG_I("playback", "tracks of %s: %s", p->key, told);
    free(told);
    if (choice.audio_id) {
        play_audio(core, p, choice.audio_id);
    } else {
        /* No opinion: what the Player picked stays. */
        p->cur_audio = 0;
        for (size_t i = 0; i < p->track_count; i++)
            if (p->tracks[i].audio && p->tracks[i].selected)
                p->cur_audio = p->tracks[i].id;
    }
    play_subtitles(core, p, choice.subtitle_id);
}

/* The audio changed: Auto subtitles follow its language. */
static void subtitles_follow_audio(bs_core *core, bs_playback *p)
{
    if (!p->subtitles_auto)
        return;
    bs_track_prefs prefs = prefs_of(core);
    bs_track_choice c = bs_track_choose_subtitles(p->tracks, p->track_count, &prefs, NULL, p->cur_audio);
    if (c.subtitle_id == p->cur_subtitles)
        return;
    play_subtitles(core, p, c.subtitle_id);
    char *told = bs_track_describe(p->tracks, p->track_count, &c);
    const char *subs = strstr(told, "subtitles ");
    BS_LOG_I("playback", "%s: Auto %s", p->key, subs ? subs : told);
    free(told);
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

/* "Auto": forget the pick of that kind and apply the rules again. */
static void pick_auto(bs_core *core, bs_playback *p, bool audio, const char *scope)
{
    sqlite3 *db = bs_core_library_db(core);
    char *error = NULL;
    if (!(audio ? bs_state_forget_audio(db, scope, &error) : bs_state_forget_subtitles(db, scope, &error)))
        BS_LOG_E("playback", "%s", error);
    free(error);
    bs_track_prefs prefs = prefs_of(core);
    if (audio) {
        p->audio_auto = true;
        p->audio_chosen = false;
        bs_track_choice c = bs_track_choose(p->tracks, p->track_count, &prefs, NULL);
        if (c.audio_id && c.audio_id != p->cur_audio)
            play_audio(core, p, c.audio_id);
        subtitles_follow_audio(core, p);
    } else {
        p->subtitles_auto = true;
        p->subtitles_chosen = false;
        bs_track_choice c = bs_track_choose_subtitles(p->tracks, p->track_count, &prefs, NULL, p->cur_audio);
        if (c.subtitle_id != p->cur_subtitles)
            play_subtitles(core, p, c.subtitle_id);
    }
}

void bs_playback_pick_track(bs_core *core, bs_playback *p, bool audio, const bs_track_entry *entry)
{
    if (!running(p) || entry->more)
        return;
    sqlite3 *db = bs_core_library_db(core);
    char *scope = bs_pb_scope_key(p);
    char *error = NULL;
    bool remember = entry->kind != BS_TRACK_COMMENTARY; /* a commentary is for this time only */
    /* Only a pick that was saved is shown as chosen; one that couldn't be
     * (state.db read-only, the disk full) still plays, for this time. */
    bool saved = remember;
    if (entry->is_auto) {
        pick_auto(core, p, audio, scope);
    } else if (audio) {
        play_audio(core, p, entry->track_id);
        if (remember && !bs_state_remember_audio(db, scope, entry->lang, &error)) {
            BS_LOG_E("playback", "%s", error);
            saved = false;
        }
        p->audio_auto = false;
        p->audio_chosen = saved;
        subtitles_follow_audio(core, p);
    } else {
        play_subtitles(core, p, entry->off ? 0 : entry->track_id);
        if (remember && !bs_state_remember_subtitles(db, scope, entry->off ? "" : entry->lang,
                                                     entry->off ? BS_TRACK_OFF : entry->kind, &error)) {
            BS_LOG_E("playback", "%s", error);
            saved = false;
        }
        p->subtitles_auto = false;
        p->subtitles_chosen = saved;
    }
    free(error);
    BS_LOG_I("playback", "%s: %s -> %s%s", scope, audio ? "audio" : "subtitles", entry->label,
             entry->is_auto ? " (pick forgotten)" : saved ? " (remembered)" : " (this time only)");
    free(scope);
}

/* ---- The pickers ---------------------------------------------------------------- */

void bs_playback_track_menu(const bs_core *core, const bs_playback *p, bool audio, bool expanded, bs_track_menu *out)
{
    bs_track_prefs prefs = prefs_of(core);
    bs_track_auto autos = {
        .following = audio ? p->audio_auto : p->subtitles_auto,
        .chosen = audio ? p->audio_chosen : p->subtitles_chosen,
        .resolves_to = audio ? bs_track_choose(p->tracks, p->track_count, &prefs, NULL).audio_id
                             : bs_track_choose_subtitles(p->tracks, p->track_count, &prefs, NULL, p->cur_audio)
                                   .subtitle_id,
    };
    bs_track_menu_build(p->tracks, p->track_count, audio, &prefs, audio ? p->cur_audio : p->cur_subtitles, expanded,
                        &autos, out);
}

void bs_playback_open_track_picker(bs_core *core, bs_playback *p, unsigned sections)
{
    if (!running(p) || !p->tracks_known || bs_core_overlay_on_top(core))
        return;
    p->shift = false; /* the picker takes no releases: Shift let go under it would stay held (PB-11) */
    bs_core_push_screen(core, BS_SCREEN_track_picker, &(bs_track_picker_params){.sections = sections});
}
