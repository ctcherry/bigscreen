/* The start-up source check as steps; see check_steps.h. */
#include "core/check_steps.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/fs_errors.h"
#include "core/path_map.h"
#include "core/sources/radarr.h"
#include "core/sources/sample_files.h"
#include "core/sources/sonarr.h"
#include "core/tunables.h"

/* ---- A sample file's outcome in words ------------------------------------------ */

void bs_check_sample_finding(const bs_check_sample_facts *facts, bs_check_finding *out)
{
    const char *name = facts->client->name;
    int err = facts->err;
    char *file = bs_path_display(facts->style, facts->mapped);
    char *to = bs_path_display(facts->style, facts->to);
    *out = (bs_check_finding){
        .kind = BS_CHECK_FINDING_SAMPLE,
        .source = facts->client->kind,
        .status = err ? BS_CHECK_FAIL : BS_CHECK_PASS,
        .folder = facts->folder_index,
        .folder_path = facts->folder,
        .report_key = "path_map",
        .err = err,
        .path = file,
    };
    if (!err) {
        out->report = bs_xasprintf("%s root folder %s maps to %s, and a sample file there is readable.", name,
                                   facts->folder, to);
        free(to);
        return;
    }
    bs_fs_why_kind why = bs_fs_why_kind_from(facts->style, facts->mapped, err, facts->unc_share_missing);
    bool share_why = why == BS_FS_WHY_NO_SHARE || why == BS_FS_WHY_NO_SERVER || why == BS_FS_WHY_SIGNIN;
    /* The --check line: chosen from the code and the path's shape. */
    if (share_why) {
        /* The share, its server or the sign-in, not the file. */
        char *text = bs_fs_why_text(facts->style, facts->mapped, why, err);
        char *hint = bs_fs_why_hint(facts->style, facts->mapped, why);
        out->report = bs_xasprintf("%s's sample file %s %s.%s%s", name, file, text, *hint ? " " : "", hint);
        free(hint);
        free(text);
    } else if (err == ENOENT || err == ENOTDIR) {
        out->report = bs_xasprintf("%s root folder %s maps to %s, but its sample file isn't there: %s. Check the "
                                   "[[path_map]] rule for %s, or run bigscreen paths.",
                                   name, facts->folder, to, file, facts->folder);
    } else if (err == EACCES || err == EPERM) {
        out->report = bs_xasprintf("bigscreen isn't allowed to read %s's sample file %s. Check its permissions on the NAS.",
                                   name, file);
    } else {
        out->report = bs_xasprintf("The Media Share couldn't read %s's sample file %s (%s). Check that the Media Share "
                                   "is mounted and healthy.",
                                   name, file, bs_fs_strerror(err));
    }
    /* The Notice: the Media Share's own state first. */
    if (share_why || !facts->share_up) {
        out->media_share = true;
        out->notice = bs_fs_share_down_sentence(facts->style, facts->share_root, facts->mapped, err);
    } else if (err == ENOENT || err == ENOTDIR) {
        out->notice = bs_xasprintf("This file isn't on the Media Share. Check the path mapping or %s. %s", name, file);
    } else if (err == EACCES || err == EPERM) {
        out->notice = bs_xasprintf("bigscreen isn't allowed to read this file. Check its permissions on the NAS. %s", file);
    } else {
        out->notice = bs_xasprintf("The Media Share couldn't read this file. %s", file);
    }
    free(to);
}

void bs_check_finding_clear(bs_check_finding *finding)
{
    free(finding->report);
    free(finding->notice);
    free(finding->path);
    *finding = (bs_check_finding){0};
}

/* ---- The steps ------------------------------------------------------------------- */

typedef enum state {
    STATE_STATUS,
    STATE_FOLDERS,
    STATE_SEARCH,
    STATE_CATALOG,
    STATE_PASS,
    STATE_DONE,
} state;

typedef struct folder_state {
    char *to;               /* through Path Mapping; NULL: no rule (already found) */
    char *mapped;           /* the sample file through Path Mapping */
    const char *share_root; /* the rule's `to` the sample went through */
    bool probing;           /* it is being opened */
} folder_state;

struct bs_check_steps {
    bs_source_kind kind;
    const bs_config *config;
    bs_path_style style;
    bs_check_samples samples;
    bs_check_emit emit;
    void *ctx;
    bs_source_client client;
    bs_source_scope scope;

    state state;
    bool http_out;      /* a GET is out */
    char http_path[64]; /* its path */
    int http_timeout_ms;
    bool catalog_asked;

    bs_root_folders folders;
    folder_state *folder;
    bs_sample_search search;
    bs_sample_files files; /* parallel to the folders, once the samples are in */
    bool no_samples;       /* the sample search failed */
    size_t cursor;         /* PASS: the next folder to look at */
    size_t probes_out;
};

bs_check_steps *bs_check_steps_new(bs_source_kind kind, const bs_config *config, bs_path_style style,
                                   bs_check_samples samples, bs_check_emit emit, void *ctx)
{
    bs_check_steps *s = bs_xcalloc(1, sizeof *s);
    s->kind = kind;
    s->config = config;
    s->style = style;
    s->samples = samples;
    s->emit = emit;
    s->ctx = ctx;
    s->client = kind == BS_SONARR ? bs_sonarr_client(NULL, &config->sonarr) : bs_radarr_client(NULL, &config->radarr);
    s->scope = kind == BS_SONARR ? BS_SOURCE_SONARR : BS_SOURCE_RADARR;
    s->state = STATE_STATUS;
    return s;
}

void bs_check_steps_free(bs_check_steps *s)
{
    if (!s)
        return;
    for (size_t i = 0; s->folder && i < s->folders.count; i++) {
        free(s->folder[i].to);
        free(s->folder[i].mapped);
    }
    free(s->folder);
    bs_sample_search_end(&s->search);
    bs_sample_files_clear(&s->files);
    bs_root_folders_clear(&s->folders);
    free(s);
}

bool bs_check_steps_done(const bs_check_steps *s) { return s->state == STATE_DONE; }

/* Emits one finding with no Notice of its own beyond `notice`. */
static void emit(bs_check_steps *s, bs_check_finding_kind kind, bs_check_status status, size_t folder,
                 const char *report_key, char *report, char *notice)
{
    bs_check_finding f = {
        .kind = kind,
        .source = s->kind,
        .status = status,
        .folder = folder,
        .folder_path = kind == BS_CHECK_FINDING_SOURCE || kind == BS_CHECK_FINDING_ROOT_FOLDERS
                           ? NULL
                           : s->folders.items[folder].path,
        .report_key = report_key,
        .report = report,
        .notice = notice,
    };
    s->emit(s->ctx, &f);
    bs_check_finding_clear(&f);
}

/* S1: a GET failed, or its body isn't the JSON expected. */
static void source_failed(bs_check_steps *s, const bs_source_reply *reply)
{
    const char *why = reply->message ? reply->message : "It didn't answer.";
    emit(s, BS_CHECK_FINDING_SOURCE, BS_CHECK_FAIL, 0, s->client.key, bs_xstrdup(why), bs_xstrdup(why));
}

static bs_check_want ask(bs_check_steps *s, const char *path, int timeout_ms)
{
    s->http_out = true;
    snprintf(s->http_path, sizeof s->http_path, "%s", path);
    s->http_timeout_ms = timeout_ms;
    return (bs_check_want){.kind = BS_CHECK_WANT_HTTP,
                           .url = bs_source_url(&s->client, path),
                           .api_key = s->client.config->api_key,
                           .timeout_ms = timeout_ms};
}

/* PASS: the next folder whose sample is to be opened, emitting what needs
 * no opening on the way. */
static bs_check_want pass(bs_check_steps *s)
{
    const bs_config *config = s->config;
    const char *name = s->client.name;
    while (s->cursor < s->folders.count) {
        size_t i = s->cursor++;
        folder_state *fs = &s->folder[i];
        const char *folder = s->folders.items[i].path;
        if (!fs->to)
            continue; /* no rule: found when the folders came in */
        if (s->no_samples) {
            char *to = bs_path_display(s->style, fs->to);
            emit(s, BS_CHECK_FINDING_FOLDER, BS_CHECK_PASS, i, "path_map",
                 bs_xasprintf("%s root folder %s maps to %s.", name, folder, to), NULL);
            free(to);
            continue;
        }
        const char *sample = s->files.paths[i];
        if (!sample) {
            char *to = bs_path_display(s->style, fs->to);
            emit(s, BS_CHECK_FINDING_SAMPLE, BS_CHECK_PASS, i, "path_map",
                 bs_xasprintf("%s root folder %s maps to %s; it has no files yet, so none was checked.", name, folder,
                              to),
                 NULL);
            free(to);
            continue;
        }
        size_t rule = 0;
        char *mapped = bs_path_map(config->path_map, config->path_map_count, s->scope, sample, &rule);
        if (!mapped) {
            char *sentence = bs_xasprintf("%s file %s has no path mapping. Run bigscreen paths on this machine.", name,
                                          sample);
            emit(s, BS_CHECK_FINDING_SAMPLE_RULE, BS_CHECK_FAIL, i, "path_map", sentence, bs_xstrdup(sentence));
            continue;
        }
        free(fs->mapped);
        fs->mapped = mapped;
        fs->share_root = config->path_map[rule].to;
        fs->probing = true;
        s->probes_out++;
        return (bs_check_want){
            .kind = BS_CHECK_WANT_PROBE, .folder = i, .path = fs->mapped, .share_root = fs->share_root};
    }
    if (!s->probes_out)
        s->state = STATE_DONE;
    return (bs_check_want){.kind = BS_CHECK_WANT_NOTHING};
}

bs_check_want bs_check_steps_next(bs_check_steps *s)
{
    switch (s->state) {
    case STATE_STATUS:
        return s->http_out ? (bs_check_want){0} : ask(s, bs_path_system_status, BS_HTTP_TIMEOUT_MS);
    case STATE_FOLDERS:
        return s->http_out ? (bs_check_want){0} : ask(s, bs_path_root_folders, BS_HTTP_TIMEOUT_MS);
    case STATE_SEARCH: {
        if (s->http_out)
            return (bs_check_want){0};
        const char *path;
        int timeout_ms;
        if (bs_sample_search_next(&s->search, &path, &timeout_ms))
            return ask(s, path, timeout_ms);
        /* The samples are in. */
        s->files = s->search.files;
        s->search.files = (bs_sample_files){0};
        s->state = STATE_PASS;
        return pass(s);
    }
    case STATE_CATALOG:
        if (s->catalog_asked)
            return (bs_check_want){0};
        s->catalog_asked = true;
        return (bs_check_want){.kind = BS_CHECK_WANT_CATALOG};
    case STATE_PASS:
        return pass(s);
    case STATE_DONE:
        break;
    }
    return (bs_check_want){0};
}

/* The root folders are in: each has a rule or is found now. */
static void folders_in(bs_check_steps *s)
{
    const bs_config *config = s->config;
    const char *name = s->client.name;
    if (!s->folders.count) {
        char *sentence = bs_xasprintf(
            "%s has no root folders, so there is nothing to map. Add one in %s's Settings > Media Management.", name,
            name);
        emit(s, BS_CHECK_FINDING_ROOT_FOLDERS, BS_CHECK_WARN, 0, s->client.key, sentence, bs_xstrdup(sentence));
        s->state = STATE_DONE;
        return;
    }
    s->folder = bs_xcalloc(s->folders.count + 1, sizeof *s->folder);
    for (size_t i = 0; i < s->folders.count; i++) {
        const char *folder = s->folders.items[i].path;
        s->folder[i].to = bs_path_map(config->path_map, config->path_map_count, s->scope, folder, NULL);
        if (!s->folder[i].to) {
            char *sentence =
                bs_xasprintf("%s root folder %s has no path mapping. Run bigscreen paths on this machine.", name, folder);
            emit(s, BS_CHECK_FINDING_FOLDER, BS_CHECK_FAIL, i, "path_map", sentence, bs_xstrdup(sentence));
        }
    }
    if (s->samples == BS_CHECK_SAMPLES_FROM_SOURCE) {
        bs_sample_search_begin(&s->search, s->kind, &s->folders);
        s->state = STATE_SEARCH;
    } else {
        bs_sample_files_init(&s->files, s->folders.count);
        s->state = STATE_CATALOG;
    }
}

void bs_check_steps_on_http(bs_check_steps *s, bs_http_response *response)
{
    if (!s->http_out)
        return;
    s->http_out = false;
    bs_source_reply reply;
    bool ok = bs_source_reply_from_response(&s->client, s->http_path, s->http_timeout_ms, response, &reply);
    switch (s->state) {
    case STATE_STATUS: {
        bs_system_status st = {0};
        if (ok)
            ok = bs_source_system_status_parse(&s->client, &st, &reply);
        if (!ok) {
            source_failed(s, &reply);
            s->state = STATE_DONE;
        } else if (st.app_name && bs_strcasecmp(st.app_name, s->client.name) != 0) {
            char *sentence = bs_xasprintf("%s.url %s points at %s, not %s. Fix %s.url.", s->client.key,
                                          s->client.config->url, st.app_name, s->client.name, s->client.key);
            emit(s, BS_CHECK_FINDING_SOURCE, BS_CHECK_FAIL, 0, s->client.key, sentence, bs_xstrdup(sentence));
            s->state = STATE_DONE;
        } else {
            emit(s, BS_CHECK_FINDING_SOURCE, BS_CHECK_PASS, 0, s->client.key,
                 bs_xasprintf("%s %s at %s answered.", s->client.name, st.version, s->client.config->url), NULL);
            s->state = STATE_FOLDERS;
        }
        bs_system_status_clear(&st);
        break;
    }
    case STATE_FOLDERS:
        if (ok)
            ok = bs_source_root_folders_parse(&s->client, &s->folders, &reply);
        if (!ok) {
            source_failed(s, &reply);
            s->state = STATE_DONE;
        } else {
            folders_in(s);
        }
        break;
    case STATE_SEARCH:
        if (ok && !bs_sample_search_answer(&s->search, reply.body, reply.body_len)) {
            bs_source_reply_bad(&s->client, s->http_path, &reply);
            ok = false;
        }
        if (!ok) {
            source_failed(s, &reply);
            s->no_samples = true;
            s->state = STATE_PASS;
        }
        break;
    default:
        break;
    }
    bs_source_reply_clear(&reply);
}

void bs_check_steps_on_probe(bs_check_steps *s, size_t folder, const bs_check_probe_answer *answer)
{
    if (s->state != STATE_PASS || folder >= s->folders.count || !s->folder[folder].probing)
        return;
    folder_state *fs = &s->folder[folder];
    bs_check_finding f;
    bs_check_sample_finding(&(bs_check_sample_facts){.client = &s->client,
                                                     .style = s->style,
                                                     .folder_index = folder,
                                                     .folder = s->folders.items[folder].path,
                                                     .to = fs->to,
                                                     .mapped = fs->mapped,
                                                     .share_root = fs->share_root,
                                                     .err = answer->err,
                                                     .share_up = answer->share_up,
                                                     .unc_share_missing = answer->unc_share_missing},
                            &f);
    fs->probing = false;
    s->probes_out--;
    if (s->cursor >= s->folders.count && !s->probes_out)
        s->state = STATE_DONE;
    s->emit(s->ctx, &f);
    bs_check_finding_clear(&f);
}

void bs_check_steps_on_catalog_paths(bs_check_steps *s, char *const *paths, size_t count)
{
    if (s->state != STATE_CATALOG)
        return;
    for (size_t i = 0; i < count; i++)
        if (paths[i] && bs_sample_files_offer(&s->folders, &s->files, paths[i]))
            break;
    s->state = STATE_PASS;
}
