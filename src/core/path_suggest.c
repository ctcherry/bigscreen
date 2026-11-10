#include "core/path_suggest.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "core/path_map.h"
#include "core/sources/radarr.h"
#include "core/sources/sample_files.h"
#include "core/sources/sonarr.h"
#include "core/tunables.h"
#include "core/util.h"

static void problem(bs_path_suggestions *s, char *sentence) { bs_ptr_list_push(&s->problems, sentence); }

/* "/tv/" -> "/tv", "D:\Media\" -> "D:\Media", "/" stays. */
static char *strip_trailing_separator(const char *path)
{
    size_t n = strlen(path);
    while (n > 1 && (path[n - 1] == '/' || path[n - 1] == '\\'))
        n--;
    if (n == 2 && path[1] == ':') /* keep "D:\" */
        n = strlen(path) > 2 ? 3 : 2;
    return bs_xstrndup(path, n);
}

static char *last_component(const char *path)
{
    char *s = strip_trailing_separator(path);
    char *slash = strrchr(s, '/');
    char *back = strrchr(s, '\\');
    char *cut = slash > back ? slash : back;
    char *name = bs_xstrdup(cut ? cut + 1 : s);
    free(s);
    return name;
}

static void add_source(bs_path_suggestions *s, const bs_source_client *c, bs_source_scope scope)
{
    bs_system_status st;
    bs_source_reply reply;
    if (!bs_source_system_status(c, &st, &reply)) {
        problem(s, bs_xstrdup(reply.message));
        bs_source_reply_clear(&reply);
        return;
    }
    bs_system_status_clear(&st);
    bs_source_reply_clear(&reply);

    bs_root_folders folders;
    if (!bs_source_root_folders(c, &folders, &reply)) {
        problem(s, bs_xstrdup(reply.message));
        bs_source_reply_clear(&reply);
        return;
    }
    bs_source_reply_clear(&reply);
    if (!folders.count)
        problem(s, bs_xasprintf("%s has no root folders, so there is nothing to map.", c->name));

    bs_sample_files samples;
    if (!bs_sample_files_find(c, &folders, &samples, &reply))
        problem(s, bs_xstrdup(reply.message)); /* still suggest by folder name */
    bs_source_reply_clear(&reply);

    s->items = bs_xrealloc(s->items, (s->count + folders.count + 1) * sizeof *s->items);
    for (size_t i = 0; i < folders.count; i++) {
        const char *folder = folders.items[i].path;
        const char *sample = samples.paths[i];
        char *below = sample ? bs_path_below(folder, sample) : NULL;
        if (below && !*below) {
            free(below);
            below = NULL;
        }
        s->items[s->count++] = (bs_path_suggestion){
            .source = scope,
            .root_folder = bs_xstrdup(folder),
            .from = strip_trailing_separator(folder),
            .sample = below ? bs_xstrdup(sample) : NULL,
            .looked_for = below ? below : last_component(folder),
        };
    }
    bs_sample_files_clear(&samples);
    bs_root_folders_clear(&folders);
}

static bool all_found(const bs_path_suggestions *s)
{
    for (size_t i = 0; i < s->count; i++)
        if (!s->items[i].to)
            return false;
    return true;
}

/* Tries `dir` against every root folder still unmatched. */
static void try_dir(bs_path_suggestions *s, const bs_fs_port *fs, const char *dir, const char *name)
{
    for (size_t i = 0; i < s->count; i++) {
        bs_path_suggestion *it = &s->items[i];
        if (it->to)
            continue;
        if (it->sample) {
            char *candidate = bs_path_join(fs->path_style, dir, it->looked_for);
            bs_fs_stat st;
            if (fs->stat(fs->self, candidate, &st) == 0 && !st.is_dir)
                it->to = bs_xstrdup(dir);
            free(candidate);
        } else if (name && *it->looked_for && bs_strcasecmp(name, it->looked_for) == 0) {
            it->to = bs_xstrdup(dir);
            it->by_name = true;
        }
    }
}

typedef struct queued_dir {
    char *path;
    int depth;
} queued_dir;

static void search_share(bs_path_suggestions *s, const bs_fs_port *fs, const char *share_root)
{
    size_t cap = 64, head = 0, tail = 0, listed = 0;
    queued_dir *queue = bs_xmalloc(cap * sizeof *queue);
    queue[tail++] = (queued_dir){bs_xstrdup(share_root), 0};
    while (head < tail && !all_found(s)) {
        queued_dir d = queue[head++];
        const char *slash = strrchr(d.path, '/');
        try_dir(s, fs, d.path, d.depth > 0 && slash ? slash + 1 : NULL);
        if (d.depth < BS_PATHS_SEARCH_MAX_DEPTH && !all_found(s)) {
            if (listed++ >= BS_PATHS_SEARCH_MAX_DIRS) {
                s->search_cut_short = true;
                free(d.path);
                break;
            }
            char **names = NULL;
            size_t count = 0;
            if (fs->list_subdirs(fs->self, d.path, &names, &count) == 0) {
                for (size_t i = 0; i < count; i++) {
                    if (names[i][0] == '.') { /* .snapshot and friends */
                        free(names[i]);
                        continue;
                    }
                    if (tail == cap)
                        queue = bs_xrealloc(queue, (cap *= 2) * sizeof *queue);
                    queue[tail++] = (queued_dir){bs_path_join(fs->path_style, d.path, names[i]), d.depth + 1};
                    free(names[i]);
                }
            }
            free(names);
        }
        free(d.path);
    }
    for (; head < tail; head++)
        free(queue[head].path);
    free(queue);
}

bs_path_suggestions *bs_path_suggest(const bs_config *config, const bs_fs_port *fs, const bs_http_port *http,
                                     const char *share_root)
{
    bs_path_suggestions *s = bs_xcalloc(1, sizeof *s);
    bs_fs_stat st;
    int err = fs->stat(fs->self, share_root, &st);
    if (err || !st.is_dir) {
        char *why = !err ? bs_xstrdup("isn't a folder")
                    : err == ENOENT ? bs_xstrdup("doesn't exist")
                                    : bs_xasprintf("can't be opened (%s)", strerror(err));
        char *shown = bs_path_display(fs->path_style, share_root);
        problem(s, bs_xasprintf("The share root %s %s. Pass the folder the Media Share is mounted under, such as /var/mnt.",
                                shown, why));
        free(shown);
        free(why);
        return s;
    }
    bs_source_client sonarr = bs_sonarr_client(http, &config->sonarr);
    bs_source_client radarr = bs_radarr_client(http, &config->radarr);
    add_source(s, &sonarr, BS_SOURCE_SONARR);
    add_source(s, &radarr, BS_SOURCE_RADARR);
    if (s->count)
        search_share(s, fs, share_root);
    return s;
}

void bs_path_suggestions_free(bs_path_suggestions *s)
{
    if (!s)
        return;
    for (size_t i = 0; i < s->count; i++) {
        bs_path_suggestion *it = &s->items[i];
        free(it->root_folder);
        free(it->from);
        free(it->sample);
        free(it->looked_for);
        free(it->to);
    }
    free(s->items);
    bs_ptr_list_clear(&s->problems, free);
    free(s);
}
