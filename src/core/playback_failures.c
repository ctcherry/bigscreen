/*
 * Playback failures and Unplayable (ticket 21), part of the Playback
 * Controller (playback.h).
 *
 * The start check: once Play has found and mapped the file, the fs port's
 * asynchronous probe opens it and reads its first bytes (a hung CIFS mount
 * must not freeze the window). The hold screen shows meanwhile; after 5 s
 * "Waiting for the Media Share…"; after 60 s it gives up as Media Share
 * unavailable. Back always works. A probe that is still out when the
 * session ends stays listed, and a Play on the same share waits for its
 * answer instead of starting another (each probe is a thread blocked in
 * the kernel). A failed check is classified by core/failure.h: the share
 * root not answering is Media Share unavailable,
 * which raises the "media-share" Notice and never marks; otherwise the
 * errno says Not on the share, Permission denied or Read error.
 *
 * The Player failing before the first frame is classified from mpv's
 * error and the last error it logged. A file-caused reason sets the
 * Unplayable mark (catalog.db: the Movie or Episode, its file's source and
 * Media Share paths, size and dateAdded). The first frame of a later Play
 * clears it.
 *
 * Partway through, an mpv error, or an early end of file with an error
 * logged (a read error ends mpv's demuxer like an EOF), stops with
 * "Playback stopped: <reason>": the Resume Point is saved at the last good
 * position, the display mode goes back, and only Damaged and Can't decode
 * mark the file. It is never marked Watched for it.
 *
 * The hung-share watchdog: while PLAYING (not paused) with the demuxer
 * reading (mpv said demuxer-cache-idle=no: its cache ran down and it is
 * waiting on the share) and time-pos not moving, a spinner with
 * "Waiting for the Media Share…" over the last frame at 5 s, and a stop as
 * above (Media Share unavailable) at 60 s. The same 5 s / 60 s apply while
 * a load hasn't reached its first frame. Every Player command is
 * asynchronous, so the stop never blocks the loop.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "core/core_internal.h"
#include "core/failure.h"
#include "core/fs_errors.h"
#include "core/library.h"
#include "core/log.h"
#include "core/playback.h"
#include "core/playback_internal.h"
#include "core/store/catalog.h"
#include "core/tunables.h"
#include "core/util.h"


static const char *source_name(const bs_playback *p) { return p->kind == BS_SUBJECT_EPISODE ? "Sonarr" : "Radarr"; }

/* ---- Outstanding probes ------------------------------------------------------ */

static bool probe_out_on(const bs_playback *p, const char *root)
{
    for (size_t i = 0; i < p->probes.count; i++)
        if (strcmp(p->probes.items[i].share_root, root) == 0)
            return true;
    return false;
}

void bs_pb_fail_free_probes(bs_playback *p)
{
    for (size_t i = 0; i < p->probes.count; i++)
        free(p->probes.items[i].share_root);
    free(p->probes.items);
    p->probes = (struct bs_pb_probes){0};
}

void bs_pb_fail_clear(bs_playback *p)
{
    free(p->path);
    free(p->source_path);
    free(p->share_root);
    free(p->heading);
    free(p->detail);
    p->path = p->source_path = p->share_root = p->heading = p->detail = NULL;
}

/* ---- Failing ------------------------------------------------------------------ */

/* The share root answers (as 20's background check decides it). For a
 * file that isn't there (ENOENT) that isn't enough: an unmounted share
 * often leaves its mount point behind as an empty folder, and a file
 * "missing" there is an outage, not a file problem, so it must not set
 * Unplayable marks (wayfinder 18). So for ENOENT the share counts as up
 * only if the file's own folder exists, or the root has sub-folders (a
 * real Movies or TV root does). Only asked after the probe answered, so
 * the share isn't hanging. */
static bool share_reachable(bs_core *core, const char *root, const char *path, int err)
{
    const bs_fs_port *fs = bs_core_ports(core)->fs;
    bs_fs_stat st;
    if (!root || fs->stat(fs->self, root, &st) != 0 || !st.is_dir)
        return false;
    if (err != ENOENT)
        return true;
    if (path) {
        char *parent = bs_path_dirname(fs->path_style, path);
        bool there = fs->stat(fs->self, parent, &st) == 0 && st.is_dir;
        free(parent);
        if (there)
            return true;
    }
    if (!fs->list_subdirs)
        return true;
    char **names = NULL;
    size_t count = 0;
    if (fs->list_subdirs(fs->self, root, &names, &count) != 0)
        return false;
    for (size_t i = 0; i < count; i++)
        free(names[i]);
    free(names);
    return count > 0;
}

static void set_mark(bs_core *core, const bs_playback *p, bs_failure reason, const char *codec)
{
    if (!p->source_path)
        return; /* the file query failed: nothing to tie a mark to */
    bs_unplayable_file file = {.episode = p->kind == BS_SUBJECT_EPISODE,
                               .key = p->key,
                               .source_path = p->source_path,
                               .path = p->path,
                               .size = p->file_size,
                               .date_added_ms = p->file_date_ms};
    char *error = NULL;
    if (!bs_catalog_set_unplayable(bs_core_library_db(core), &file, bs_failure_id(reason),
                                   reason == BS_FAILURE_CANT_DECODE ? codec : NULL, &error)) {
        BS_LOG_E("playback", "%s", error);
        free(error);
        return;
    }
    char *shown = bs_core_shown_path(core, p->path);
    BS_LOG_I("playback", "%s is Unplayable: %s", shown, bs_failure_id(reason));
    free(shown);
    bs_core_data_changed(core, BS_CHANGE_UNPLAYABLE); /* the mark and reason line, everywhere */
}

/* Shows the reason (and marks, raises the Notice, stops mid-play). `raw`
 * is the errno text or mpv's message, for the log and Unknown's detail. */
static void fail(bs_core *core, bs_playback *p, bs_failure reason, const char *codec, const char *raw, bool mid_play)
{
    char *shown = p->path ? bs_core_shown_path(core, p->path) : bs_xstrdup(p->key);
    char *shown_root = p->share_root ? bs_core_shown_path(core, p->share_root) : NULL;
    BS_LOG_W("playback", "%s %s: %s (%s)", mid_play ? "playback stopped:" : "couldn't play", shown,
             bs_failure_id(reason), raw && *raw ? raw : "no detail");
    if (reason == BS_FAILURE_SHARE_UNAVAILABLE)
        bs_core_notice_raise(core, "media-share", "The Media Share isn't available at %s.", shown_root);
    if (p->path && (mid_play ? bs_failure_marks_mid_play(reason) : bs_failure_marks_at_start(reason)))
        set_mark(core, p, reason, codec);
    const bs_player_port *player = bs_core_ports(core)->player;
    if (p->player_loaded && player && player->stop)
        player->stop(player->self);
    p->player_loaded = false;
    if (mid_play) {
        /* The last good position; never Watched because of this. */
        bs_pb_save(core, p, "playback stopped");
        bs_pb_switch_restore(core, p);
        bs_pb_close_overlays(core);
    } else if (p->early_fps > 0) {
        /* Switched early for a file that didn't open: the message shows at
         * the original rate. */
        bs_pb_switch_restore(core, p);
        p->early_fps = 0;
    }
    char *detail = NULL;
    if (reason == BS_FAILURE_NOT_FOUND)
        detail = bs_xstrdup(p->path ? shown : NULL);
    else if (reason == BS_FAILURE_PERMISSION)
        detail = bs_xstrdup("Run bigscreen --check --files to list every file with this problem.");
    else if (reason == BS_FAILURE_UNKNOWN && raw && *raw)
        detail = bs_xstrdup(raw);
    bs_pb_show_failure(core, p,
                       bs_failure_sentence(reason, reason == BS_FAILURE_SHARE_UNAVAILABLE ? shown_root : codec,
                                           source_name(p)));
    free(shown_root);
    free(shown);
    free(p->heading);
    p->heading = mid_play ? bs_xstrdup("Playback stopped") : NULL;
    free(p->detail);
    p->detail = detail;
    p->waiting = false;
    p->probe_id = 0;
    p->share_wait = false;
    p->stall_since_ms = -1;
}

/* ---- The start check ------------------------------------------------------------ */

static void on_answer(bs_core *core, bs_playback *p, int err)
{
    if (!err) {
        bs_core_notice_clear(core, "media-share");
        p->waiting = false;
        p->stall_since_ms = bs_pb_monotonic_now(core); /* now the load */
        bs_pb_load(core, p);
        return;
    }
    bool up = share_reachable(core, p->share_root, p->path, err);
    if (up)
        bs_core_notice_clear(core, "media-share");
    fail(core, p, bs_failure_from_errno(err, up), NULL, bs_fs_strerror(err), false);
}

static void start_probe(bs_core *core, bs_playback *p)
{
    const bs_fs_port *fs = bs_core_ports(core)->fs;
    if (!fs->probe_start) {
        on_answer(core, p, fs->probe_readable(fs->self, p->path));
        return;
    }
    uint64_t id = bs_core_next_request_id(core);
    p->probes.items = bs_xrealloc(p->probes.items, (p->probes.count + 1) * sizeof *p->probes.items);
    p->probes.items[p->probes.count++] = (struct bs_pb_probe){.id = id, .share_root = bs_xstrdup(p->share_root)};
    p->probe_id = id;
    fs->probe_start(fs->self, p->path, id); /* the answer may come inside it */
}

void bs_pb_fail_check(bs_core *core, bs_playback *p, char *path, const char *share_root)
{
    p->path = path;
    p->share_root = bs_xstrdup(share_root);
    p->file_size = p->file_date_ms = -1;
    free(p->source_path);
    p->source_path = NULL;
    bs_library_file file;
    if (bs_library_file_of(bs_core_library_db(core), p->kind ? p->kind : BS_SUBJECT_MOVIE, p->key, &file)) {
        p->file_size = file.size;
        p->file_date_ms = file.date_added_ms;
        p->source_path = file.source_path; /* taken */
        file.source_path = NULL;
        bs_library_file_clear(&file);
    }
    p->stall_since_ms = bs_pb_monotonic_now(core);
    if (probe_out_on(p, share_root)) {
        /* That share hasn't answered an earlier check: wait for it. */
        char *shown = bs_core_shown_path(core, share_root);
        BS_LOG_I("playback", "%s: waiting for the Media Share at %s to answer", p->key, shown);
        free(shown);
        p->share_wait = true;
        p->waiting = true;
        return;
    }
    start_probe(core, p);
}

bool bs_playback_on_fs_result(bs_core *core, bs_playback *p, uint64_t id, int err)
{
    size_t i = 0;
    while (i < p->probes.count && p->probes.items[i].id != id)
        i++;
    if (i == p->probes.count)
        return false;
    char *root = p->probes.items[i].share_root;
    memmove(&p->probes.items[i], &p->probes.items[i + 1], (p->probes.count - i - 1) * sizeof *p->probes.items);
    p->probes.count--;
    bool starting = p->active && p->phase == BS_PLAYBACK_STARTING;
    if (starting && p->probe_id == id) {
        p->probe_id = 0;
        on_answer(core, p, err);
    } else {
        char *shown = bs_core_shown_path(core, root);
        BS_LOG_D("playback", "late start check on %s: %s", shown, err ? bs_fs_strerror(err) : "fine");
        free(shown);
        if (!err)
            bs_core_notice_clear(core, "media-share");
        if (starting && p->share_wait && p->share_root && strcmp(p->share_root, root) == 0 &&
            !probe_out_on(p, root)) {
            p->share_wait = false; /* it answers again: check our file */
            start_probe(core, p);
        }
    }
    free(root);
    return true;
}

/* ---- The Player ------------------------------------------------------------------- */

void bs_pb_fail_on_loaded(bs_core *core, bs_playback *p)
{
    p->waiting = false;
    p->stall_since_ms = -1;
    if (!p->path)
        return;
    bool cleared = false;
    char *error = NULL;
    if (!bs_catalog_clear_unplayable(bs_core_library_db(core), p->path, &cleared, &error)) {
        BS_LOG_E("playback", "%s", error);
        free(error);
    } else if (cleared) {
        char *shown = bs_core_shown_path(core, p->path);
        BS_LOG_I("playback", "%s plays now: no longer Unplayable", shown);
        free(shown);
        bs_core_data_changed(core, BS_CHANGE_UNPLAYABLE);
    }
}

static bool ended_early(const bs_playback *p)
{
    return p->duration_ms > 0 && p->position_ms >= 0 && p->duration_ms - p->position_ms > BS_PB_EARLY_END_MS &&
           p->position_ms < p->duration_ms * BS_PB_EARLY_END_PERCENT / 100;
}

bool bs_pb_fail_ended_early(const bs_playback *p) { return ended_early(p); }

bool bs_pb_fail_on_end(bs_core *core, bs_playback *p, const bs_player_event *e)
{
    bool mid_play = p->loaded;
    if (mid_play && e->end_reason != BS_PLAYER_END_ERROR &&
        !(e->end_reason == BS_PLAYER_END_EOF && e->detail && *e->detail && ended_early(p)))
        return false; /* it ended as files do */
    p->player_loaded = false; /* the Player is done with it */
    char *codec = NULL;
    bs_failure reason;
    if (mid_play && e->end_reason == BS_PLAYER_END_EOF)
        /* mpv ended the file, not with an error: the only evidence is
         * that the stream stopped. A read error, whatever was logged, so
         * never Damaged and never an Unplayable mark (PB-4). */
        reason = BS_FAILURE_READ_ERROR;
    else
        reason = bs_failure_from_player(e->text, e->detail, &codec);
    char *raw = e->detail && *e->detail ? bs_xasprintf("%s%s%s", e->text ? e->text : "", e->text ? ": " : "", e->detail)
                                        : bs_xstrdup(e->text ? e->text : "");
    fail(core, p, reason, codec, raw, mid_play);
    free(raw);
    free(codec);
    return true;
}

bool bs_pb_fail_on_progress(bs_core *core, bs_playback *p)
{
    if (p->phase != BS_PLAYBACK_PLAYING)
        return false;
    p->stall_since_ms = bs_pb_monotonic_now(core);
    if (!p->waiting)
        return false;
    p->waiting = false;
    BS_LOG_I("playback", "%s moves again", p->key);
    return true;
}

void bs_pb_fail_on_cache(bs_playback *p, bool idle) { p->cache_reading = !idle; }

/* ---- The watchdog ------------------------------------------------------------------- */

static bool watched_now(const bs_playback *p)
{
    if (!p->active || p->stall_since_ms < 0)
        return false;
    if (p->phase == BS_PLAYBACK_STARTING)
        return p->probe_id || p->share_wait || (p->player_loaded && !p->loaded);
    return p->phase == BS_PLAYBACK_PLAYING && p->cache_reading;
}

int64_t bs_pb_fail_deadline(const bs_playback *p)
{
    if (!watched_now(p))
        return -1;
    return p->stall_since_ms + (p->waiting ? BS_PB_WAIT_GIVE_UP_MS : BS_PB_WAIT_SHOWN_MS);
}

bool bs_pb_fail_tick(bs_core *core, bs_playback *p, int64_t now_ms)
{
    if (!watched_now(p))
        return false;
    int64_t stalled = now_ms - p->stall_since_ms;
    if (stalled >= BS_PB_WAIT_GIVE_UP_MS) {
        bool mid_play = p->phase == BS_PLAYBACK_PLAYING;
        BS_LOG_W("playback", "%s: the Media Share didn't answer for %lld s", p->key, (long long)(stalled / 1000));
        fail(core, p, BS_FAILURE_SHARE_UNAVAILABLE, NULL, "no answer for " BS_STR(BS_PB_WAIT_GIVE_UP_S) " s", mid_play);
        return true;
    }
    if (stalled >= BS_PB_WAIT_SHOWN_MS && !p->waiting) {
        BS_LOG_I("playback", "%s: waiting for the Media Share", p->key);
        p->waiting = true;
        return true;
    }
    return false;
}

void bs_pb_fail_build_model(const bs_playback *p, bs_model_playback *out)
{
    out->waiting = p->waiting;
    if (p->phase != BS_PLAYBACK_MESSAGE)
        return;
    out->heading = p->heading ? bs_xstrdup(p->heading)
                              : bs_xasprintf("Couldn't play %s", p->title && *p->title ? p->title : "this");
    out->detail = p->detail ? bs_xstrdup(p->detail) : NULL;
}
