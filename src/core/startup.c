#include "core/startup.h"
#include "core/input_mapper.h"

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "core/fs_errors.h"
#include "core/util.h"

void bs_check_report_add(bs_check_report *report, bs_check_status status, const char *key, const char *fmt, ...)
{
    if (report->count == report->cap) {
        report->cap = report->cap ? report->cap * 2 : 16;
        report->items = bs_xrealloc(report->items, report->cap * sizeof *report->items);
    }
    va_list ap;
    va_start(ap, fmt);
    report->items[report->count++] = (bs_check){
        .status = status,
        .key = bs_xstrdup(key),
        .message = bs_xvasprintf(fmt, ap),
    };
    va_end(ap);
}

size_t bs_check_report_count(const bs_check_report *report, bs_check_status status)
{
    size_t n = 0;
    for (size_t i = 0; i < report->count; i++)
        if (report->items[i].status == status)
            n++;
    return n;
}

void bs_check_report_clear(bs_check_report *report)
{
    for (size_t i = 0; i < report->count; i++) {
        free(report->items[i].key);
        free(report->items[i].message);
    }
    free(report->items);
    *report = (bs_check_report){0};
}

static void check_config(bs_startup *s, const bs_fs_port *fs, const bs_paths *paths, const char *config_path)
{
    s->config_result = bs_config_load(fs, paths->home, paths->account, config_path, paths->flatpak_id != NULL);
    const bs_diags *diags = &s->config_result->diags;
    for (size_t i = 0; i < diags->count; i++) {
        const bs_diag *d = &diags->items[i];
        if (d->line > 0)
            bs_check_report_add(&s->report, d->severity == BS_ERROR ? BS_CHECK_FAIL : BS_CHECK_WARN, d->key,
                                "%s (line %d)", d->message, d->line);
        else
            bs_check_report_add(&s->report, d->severity == BS_ERROR ? BS_CHECK_FAIL : BS_CHECK_WARN, d->key, "%s",
                                d->message);
    }
    if (s->config_result->config) {
        char *shown = bs_paths_display(paths, fs->path_style, config_path);
        bs_check_report_add(&s->report, BS_CHECK_PASS, "", "The config file %s is valid.", shown);
        free(shown);
    }
}

static void check_path_map(bs_check_report *report, const bs_fs_port *fs, const bs_config *config)
{
    for (size_t i = 0; i < config->path_map_count; i++) {
        const bs_path_rule *rule = &config->path_map[i];
        char *key = bs_xasprintf("path_map[%zu].to", i + 1);
        bs_fs_stat st;
        int err = fs->stat(fs->self, rule->to, &st);
        char *to = bs_path_display(fs->path_style, rule->to);
        if (!err && st.is_dir)
            bs_check_report_add(report, BS_CHECK_PASS, key, "[[path_map]] rule %zu to \"%s\" exists.", i + 1,
                                to);
        else if (!err)
            bs_check_report_add(report, BS_CHECK_FAIL, key,
                                "[[path_map]] rule %zu to \"%s\" is a file, not a folder. Point it at the folder on the Media Share.",
                                i + 1, to);
        else {
            bs_fs_why_kind kind = bs_fs_why_kind_of(fs, rule->to, err);
            char *why = bs_fs_why_text(fs->path_style, rule->to, kind, err);
            char *advice = bs_fs_why_hint(fs->path_style, rule->to, kind);
            const char *hint = *advice ? advice
                               : kind == BS_FS_WHY_MISSING
                                   ? "Check that the Media Share is mounted, or fix the path."
                               : kind == BS_FS_WHY_NO_SHARE ? "Check the share name, or run bigscreen paths."
                               : kind == BS_FS_WHY_DENIED ? "Check its permissions on the NAS."
                                                          : "Check that the Media Share is mounted and readable.";
            bs_check_report_add(report, BS_CHECK_FAIL, key, "[[path_map]] rule %zu to \"%s\" %s. %s", i + 1, to, why,
                                hint);
            free(advice);
            free(why);
        }
        free(to);
        free(key);
    }
}

static void check_dir(bs_startup *s, const bs_fs_port *fs, const bs_paths *paths, const char *key,
                      const char *label, const char *dir)
{
    int err = fs->make_dirs(fs->self, dir, 0700);
    if (!err)
        err = fs->probe_writable_dir(fs->self, dir);
    char *shown = bs_paths_display(paths, fs->path_style, dir);
    if (err)
        bs_check_report_add(&s->report, BS_CHECK_FAIL, key,
                            "bigscreen can't write to its %s folder %s (%s). Check that folder's permissions.", label,
                            shown, bs_fs_strerror(err));
    else
        bs_check_report_add(&s->report, BS_CHECK_PASS, key, "The %s folder %s is writable.", label, shown);
    free(shown);
}

bs_startup *bs_startup_run_config(const bs_fs_port *fs, const bs_paths *paths, const char *config_path)
{
    bs_startup *s = bs_xcalloc(1, sizeof *s);
    bs_fs_stat st;
    if (fs->stat(fs->self, config_path, &st) == ENOENT) {
        s->needs_setup = true;
        char *shown = bs_paths_display(paths, fs->path_style, config_path);
        int err = bs_config_write_template(fs, config_path);
        if (err)
            bs_check_report_add(&s->report, BS_CHECK_FAIL, "",
                                "bigscreen needs setting up, but can't write a config template to %s (%s). Create that file by hand, then run bigscreen paths.",
                                shown, bs_fs_strerror(err));
        else
            bs_check_report_add(&s->report, BS_CHECK_FAIL, "",
                                "bigscreen needs setting up: edit %s, then run bigscreen paths.", shown);
        free(shown);
        return s;
    }

    check_config(s, fs, paths, config_path);
    s->shares_at = s->report.count; /* the [[path_map]] lines go here */
    if (s->config_result->config)
        bs_input_check_keys(s->config_result->config, NULL, &s->report); /* [keys]: skipped entries warn, conflicts block */
    return s;
}

/* Puts `extra`'s items into `report` at `at`, in order; empties `extra`. */
static void report_insert(bs_check_report *report, size_t at, bs_check_report *extra)
{
    if (!extra->count)
        return;
    if (report->count + extra->count > report->cap) {
        report->cap = report->count + extra->count;
        report->items = bs_xrealloc(report->items, report->cap * sizeof *report->items);
    }
    memmove(&report->items[at + extra->count], &report->items[at], (report->count - at) * sizeof *report->items);
    memcpy(&report->items[at], extra->items, extra->count * sizeof *extra->items);
    report->count += extra->count;
    free(extra->items);
    *extra = (bs_check_report){0};
}

void bs_startup_check_shares(const bs_startup *startup, const bs_fs_port *fs, bs_check_report *out)
{
    *out = (bs_check_report){0};
    if (!startup->needs_setup && startup->config_result->config)
        check_path_map(out, fs, startup->config_result->config);
}

void bs_startup_add_shares(bs_startup *startup, bs_check_report *shares)
{
    if (startup->needs_setup) {
        bs_check_report_clear(shares);
        return;
    }
    report_insert(&startup->report, startup->shares_at, shares);
}

void bs_startup_check_dirs(bs_startup *s, const bs_fs_port *fs, const bs_paths *paths)
{
    if (s->needs_setup)
        return;
    check_dir(s, fs, paths, "dirs.cache", "cache", paths->dirs.cache);
    check_dir(s, fs, paths, "dirs.data", "data", paths->dirs.data);
    check_dir(s, fs, paths, "dirs.state", "state and log", paths->dirs.state);
}

bs_startup *bs_startup_run_blocking(const bs_fs_port *fs, const bs_paths *paths, const char *config_path)
{
    bs_startup *s = bs_startup_run_config(fs, paths, config_path);
    bs_check_report shares;
    bs_startup_check_shares(s, fs, &shares);
    bs_startup_add_shares(s, &shares);
    bs_startup_check_dirs(s, fs, paths);
    return s;
}

bool bs_startup_ok(const bs_startup *startup) { return bs_check_report_count(&startup->report, BS_CHECK_FAIL) == 0; }

void bs_startup_free(bs_startup *startup)
{
    if (!startup)
        return;
    bs_config_result_free(startup->config_result);
    bs_check_report_clear(&startup->report);
    free(startup);
}
