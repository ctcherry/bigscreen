/* The non-blocking startup tier: Catalog Source status, root folder rules
 * and one sample file per root folder (see startup.h). */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "core/fs_errors.h"
#include "core/path_map.h"
#include "core/sources/radarr.h"
#include "core/sources/sample_files.h"
#include "core/sources/sonarr.h"
#include "core/startup.h"
#include "core/util.h"

static bool check_status(bs_check_report *report, const bs_source_client *c)
{
    bs_system_status st;
    bs_source_reply reply;
    bool ok = bs_source_system_status(c, &st, &reply);
    if (!ok) {
        bs_check_report_add(report, BS_CHECK_FAIL, c->key, "%s", reply.message);
    } else if (st.app_name && bs_strcasecmp(st.app_name, c->name) != 0) {
        bs_check_report_add(report, BS_CHECK_FAIL, c->key, "%s.url %s points at %s, not %s. Fix %s.url.", c->key,
                            c->config->url, st.app_name, c->name, c->key);
        ok = false;
    } else {
        bs_check_report_add(report, BS_CHECK_PASS, c->key, "%s %s at %s answered.", c->name, st.version,
                            c->config->url);
    }
    bs_system_status_clear(&st);
    bs_source_reply_clear(&reply);
    return ok;
}

typedef struct source_check {
    bs_check_report *report;
    const bs_fs_port *fs;
    const bs_config *config;
} source_check;

static void check_folders(const source_check *sc, const bs_source_client *c, bs_source_scope scope)
{
    bs_root_folders folders;
    bs_source_reply reply;
    if (!bs_source_root_folders(c, &folders, &reply)) {
        bs_check_report_add(sc->report, BS_CHECK_FAIL, c->key, "%s", reply.message);
        bs_source_reply_clear(&reply);
        return;
    }
    bs_source_reply_clear(&reply);
    if (!folders.count) {
        bs_check_report_add(sc->report, BS_CHECK_WARN, c->key,
                            "%s has no root folders, so there is nothing to map. Add one in %s's Settings > Media Management.",
                            c->name, c->name);
        bs_root_folders_clear(&folders);
        return;
    }
    bs_sample_files samples;
    bool have_samples = bs_sample_files_find(c, &folders, &samples, &reply);
    if (!have_samples)
        bs_check_report_add(sc->report, BS_CHECK_FAIL, c->key, "%s", reply.message);
    bs_source_reply_clear(&reply);

    const bs_config *config = sc->config;
    for (size_t i = 0; i < folders.count; i++) {
        const char *folder = folders.items[i].path;
        size_t rule = 0;
        char *to = bs_path_map(config->path_map, config->path_map_count, scope, folder, &rule);
        if (!to) {
            bs_check_report_add(sc->report, BS_CHECK_FAIL, "path_map",
                                "%s root folder %s has no path mapping. Run bigscreen paths on this machine.", c->name,
                                folder);
            continue;
        }
        char *shown_to = bs_path_display(sc->fs->path_style, to); /* from here on, only shown */
        free(to);
        to = shown_to;
        if (!have_samples) {
            bs_check_report_add(sc->report, BS_CHECK_PASS, "path_map", "%s root folder %s maps to %s.", c->name,
                                folder, to);
        } else {
            const char *sample = samples.paths[i];
            char *mapped =
                sample ? bs_path_map(config->path_map, config->path_map_count, scope, sample, NULL) : NULL;
            int err = mapped ? sc->fs->probe_readable(sc->fs->self, mapped) : 0;
            bs_fs_why_kind kind = err ? bs_fs_why_kind_of(sc->fs, mapped, err) : BS_FS_WHY_OTHER;
            char *share_why = NULL, *share_hint = NULL;
            if (kind == BS_FS_WHY_NO_SHARE || kind == BS_FS_WHY_NO_SERVER || kind == BS_FS_WHY_SIGNIN) {
                share_why = bs_fs_why_text(sc->fs->path_style, mapped, kind, err);
                share_hint = bs_fs_why_hint(sc->fs->path_style, mapped, kind);
            }
            if (mapped) {
                char *shown = bs_path_display(sc->fs->path_style, mapped);
                free(mapped);
                mapped = shown;
            }
            if (!sample)
                bs_check_report_add(sc->report, BS_CHECK_PASS, "path_map",
                                    "%s root folder %s maps to %s; it has no files yet, so none was checked.",
                                    c->name, folder, to);
            else if (!mapped)
                bs_check_report_add(sc->report, BS_CHECK_FAIL, "path_map",
                                    "%s file %s has no path mapping. Run bigscreen paths on this machine.", c->name,
                                    sample);
            else if (!err)
                bs_check_report_add(sc->report, BS_CHECK_PASS, "path_map",
                                    "%s root folder %s maps to %s, and a sample file there is readable.", c->name,
                                    folder, to);
            else if (share_why)
                /* The share, its server or the sign-in, not the file. */
                bs_check_report_add(sc->report, BS_CHECK_FAIL, "path_map", "%s's sample file %s %s.%s%s", c->name,
                                    mapped, share_why, *share_hint ? " " : "",
                                    *share_hint ? share_hint : "");
            else if (err == ENOENT || err == ENOTDIR)
                bs_check_report_add(sc->report, BS_CHECK_FAIL, "path_map",
                                    "%s root folder %s maps to %s, but its sample file isn't there: %s. Check the [[path_map]] rule for %s, or run bigscreen paths.",
                                    c->name, folder, to, mapped, folder);
            else if (err == EACCES || err == EPERM)
                bs_check_report_add(sc->report, BS_CHECK_FAIL, "path_map",
                                    "bigscreen isn't allowed to read %s's sample file %s. Check its permissions on the NAS.",
                                    c->name, mapped);
            else
                bs_check_report_add(sc->report, BS_CHECK_FAIL, "path_map",
                                    "The Media Share couldn't read %s's sample file %s (%s). Check that the Media Share is mounted and healthy.",
                                    c->name, mapped, bs_fs_strerror(err));
            free(share_why);
            free(share_hint);
            free(mapped);
        }
        free(to);
    }
    bs_sample_files_clear(&samples);
    bs_root_folders_clear(&folders);
}

void bs_startup_run_sources(bs_startup *startup, const bs_fs_port *fs, const bs_http_port *http)
{
    if (!startup->config_result || !startup->config_result->config)
        return;
    const bs_config *config = startup->config_result->config;
    source_check sc = {.report = &startup->report, .fs = fs, .config = config};
    bs_source_client sonarr = bs_sonarr_client(http, &config->sonarr);
    bs_source_client radarr = bs_radarr_client(http, &config->radarr);
    if (check_status(sc.report, &sonarr))
        check_folders(&sc, &sonarr, BS_SOURCE_SONARR);
    if (check_status(sc.report, &radarr))
        check_folders(&sc, &radarr, BS_SOURCE_RADARR);
}
