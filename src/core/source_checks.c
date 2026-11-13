/* The non-blocking startup tier for `bigscreen --check` (see startup.h):
 * the blocking driver of the source check's steps (check_steps.h), which
 * the app runs asynchronously (background_checks.c). `--check` never runs
 * the loop, so the port's blocking calls are allowed here (ADR 0008). */
#include <stdlib.h>

#include "core/check_steps.h"
#include "core/fs_errors.h"
#include "core/startup.h"
#include "core/util.h"

typedef struct collected {
    bs_check_status status;
    char *key, *message;
    size_t rank; /* 0: about the source; 1 + folder index: about that root folder */
} collected;

typedef struct collected_list {
    collected *items;
    size_t count;
} collected_list;

/* Keeps the report's order: the source's lines first, then one per root
 * folder in the source's order, whatever order they were found in. */
static void collect(void *ctx, const bs_check_finding *f)
{
    collected_list *list = ctx;
    size_t rank = f->kind == BS_CHECK_FINDING_SOURCE || f->kind == BS_CHECK_FINDING_ROOT_FOLDERS ? 0 : 1 + f->folder;
    size_t at = list->count;
    for (size_t i = 0; i < list->count; i++)
        if (list->items[i].rank > rank) {
            at = i;
            break;
        }
    list->items = bs_xrealloc(list->items, (list->count + 1) * sizeof *list->items);
    for (size_t i = list->count; i > at; i--)
        list->items[i] = list->items[i - 1];
    list->items[at] = (collected){
        .status = f->status, .key = bs_xstrdup(f->report_key), .message = bs_xstrdup(f->report), .rank = rank};
    list->count++;
}

static void run_source(bs_check_report *report, const bs_config *config, const bs_fs_port *fs,
                       const bs_http_port *http, bs_source_kind kind)
{
    collected_list list = {0};
    bs_check_steps *steps =
        bs_check_steps_new(kind, config, fs->path_style, BS_CHECK_SAMPLES_FROM_SOURCE, collect, &list);
    for (;;) {
        bs_check_want w = bs_check_steps_next(steps);
        if (w.kind == BS_CHECK_WANT_HTTP) {
            bs_http_response res = {0};
            http->get(http->self, &(bs_http_request){.url = w.url, .api_key = w.api_key, .timeout_ms = w.timeout_ms},
                      &res);
            bs_check_steps_on_http(steps, &res);
            bs_http_response_clear(&res);
            free(w.url);
        } else if (w.kind == BS_CHECK_WANT_PROBE) {
            int err = fs->probe_readable(fs->self, w.path);
            bs_check_steps_on_probe(
                steps, w.folder,
                &(bs_check_probe_answer){.err = err,
                                         .share_up = true,
                                         .unc_share_missing =
                                             err && bs_fs_why_kind_of(fs, w.path, err) == BS_FS_WHY_NO_SHARE});
        } else {
            break; /* over (the catalog is never asked for here) */
        }
    }
    bs_check_steps_free(steps);
    for (size_t i = 0; i < list.count; i++) {
        bs_check_report_add(report, list.items[i].status, list.items[i].key, "%s", list.items[i].message);
        free(list.items[i].key);
        free(list.items[i].message);
    }
    free(list.items);
}

void bs_startup_run_sources(bs_startup *startup, const bs_fs_port *fs, const bs_http_port *http)
{
    if (!startup->config_result || !startup->config_result->config)
        return;
    const bs_config *config = startup->config_result->config;
    run_source(&startup->report, config, fs, http, BS_SONARR);
    run_source(&startup->report, config, fs, http, BS_RADARR);
}
