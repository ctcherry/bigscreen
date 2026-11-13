#include "core/path_suggest.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "core/fs_errors.h"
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

/* ---- Share roots ---------------------------------------------------------- */

void bs_share_roots_add(bs_share_roots *r, bs_share_root_kind kind, const char *path, const char *label)
{
    r->items = bs_xrealloc(r->items, (r->count + 1) * sizeof *r->items);
    r->items[r->count++] = (bs_share_root){
        .kind = kind,
        .path = bs_xstrdup(path),
        .label = label ? bs_xstrdup(label) : NULL,
    };
}

/* Adds a copy of `r`, keeping where it came from. */
static void roots_add_copy(bs_share_roots *out, const bs_share_root *r, const char *path)
{
    bs_share_roots_add(out, r->kind, path, r->label);
    out->items[out->count - 1].given = r->given;
}

void bs_share_roots_clear(bs_share_roots *r)
{
    for (size_t i = 0; i < r->count; i++) {
        free(r->items[i].path);
        free(r->items[i].label);
    }
    free(r->items);
    *r = (bs_share_roots){0};
}

/* "//nas/media/" -> "//nas/media"; "Z:" -> "Z:/" (the drive's root, not
 * its current folder). */
static char *root_path(bs_path_style style, const char *path)
{
    char *root = strip_trailing_separator(path);
    if (style == BS_PATH_WINDOWS && strlen(root) == 2 && root[1] == ':') {
        char *drive = bs_xasprintf("%s/", root);
        free(root);
        return drive;
    }
    return root;
}

/* Do two roots name the same folder? Trailing separators don't count, and
 * Windows paths compare without case. */
static bool same_root(bs_path_style style, const char *a, const char *b)
{
    char *x = strip_trailing_separator(a), *y = strip_trailing_separator(b);
    bool same = style == BS_PATH_WINDOWS ? bs_strcasecmp(x, y) == 0 : strcmp(x, y) == 0;
    free(x);
    free(y);
    return same;
}

static int label_cmp(const bs_share_root *a, const bs_share_root *b)
{
    return bs_strcasecmp(a->label ? a->label : "", b->label ? b->label : "");
}

/* The roots in search order without duplicates: folders and host shares as
 * listed, drives by letter; the first of two with the same UNC wins, so a
 * drive's letter is kept over the same share found on its host. */
static void merge_roots(bs_path_style style, const bs_share_roots *in, bs_share_roots *out)
{
    static const bs_share_root_kind order[] = {BS_SHARE_ROOT_FOLDER, BS_SHARE_ROOT_DRIVE, BS_SHARE_ROOT_REMEMBERED,
                                               BS_SHARE_ROOT_HOST_SHARE};
    for (size_t k = 0; k < sizeof order / sizeof *order; k++) {
        size_t first = out->count;
        for (size_t i = 0; in && i < in->count; i++) {
            const bs_share_root *r = &in->items[i];
            if (r->kind != order[k] || !r->path || !*r->path)
                continue;
            char *path = root_path(style, r->path);
            bool dup = false;
            for (size_t j = 0; j < out->count && !dup; j++)
                dup = same_root(style, out->items[j].path, path);
            if (!dup)
                roots_add_copy(out, r, path);
            free(path);
        }
        if (order[k] != BS_SHARE_ROOT_DRIVE && order[k] != BS_SHARE_ROOT_REMEMBERED)
            continue;
        /* Insertion sort by letter: a handful of drives, and stable. */
        for (size_t i = first + 1; i < out->count; i++) {
            bs_share_root r = out->items[i];
            size_t j = i;
            for (; j > first && label_cmp(&out->items[j - 1], &r) > 0; j--)
                out->items[j] = out->items[j - 1];
            out->items[j] = r;
        }
    }
}

/* "Z: (\\nas\media)", "The share root /var/mnt" or "\\nas\tv", for a
 * problem sentence. */
static char *root_shown(bs_path_style style, const bs_share_root *r)
{
    char *path = bs_path_display(style, r->path);
    char *shown = r->label ? bs_xasprintf("%s (%s)", r->label, path)
                  : r->kind == BS_SHARE_ROOT_FOLDER ? bs_xasprintf("The share root %s", path)
                                                    : bs_xstrdup(path);
    free(path);
    return shown;
}

/* One line for a root that can't be searched: a skip note for one
 * bigscreen found itself (a host lists shares the account can't read), a
 * problem for one the admin named or a folder root. */
static void root_problem(bs_path_suggestions *s, const bs_fs_port *fs, const bs_share_root *r, int err)
{
    bs_path_style style = fs->path_style;
    bs_fs_why_kind kind = err ? bs_fs_why_kind_of(fs, r->path, err) : BS_FS_WHY_OTHER;
    char *why = err ? bs_fs_why_text(style, r->path, kind, err) : bs_xstrdup("isn't a folder");
    char *shown = root_shown(style, r);
    if (!r->given && r->kind != BS_SHARE_ROOT_FOLDER) {
        bs_ptr_list_push(&s->skipped, bs_xasprintf("%s skipped: %s.", shown, why));
        free(shown);
        free(why);
        return;
    }
    /* The server and sign-in advice beats the general hint. */
    char *advice = err ? bs_fs_why_hint(style, r->path, kind) : bs_xstrdup("");
    const char *hint = *advice ? advice
                       : r->kind != BS_SHARE_ROOT_FOLDER ? ""
                       : style == BS_PATH_WINDOWS
                           ? "Pass the drive or share the Media Share is on, such as Z: or \\\\nas\\media."
                           : "Pass the folder the Media Share is mounted under, such as /var/mnt.";
    problem(s, bs_xasprintf("%s %s.%s%s", shown, why, *hint ? " " : "", hint));
    free(advice);
    free(shown);
    free(why);
}

/* ---- Hosts ------------------------------------------------------------------ */

char *bs_host_first_label(const char *name)
{
    size_t n = name ? strcspn(name, ".") : 0;
    return n ? bs_xstrndup(name, n) : NULL;
}

bool bs_host_is_ip_literal(const char *host)
{
    if (!host || !*host)
        return false;
    if (strchr(host, ':'))
        return true; /* only IPv6 literals have colons (url_host drops the port) */
    /* IPv4: four dot-separated decimal parts, 0-255. */
    int parts = 0;
    for (const char *p = host; *p;) {
        int value = 0, digits = 0;
        for (; *p >= '0' && *p <= '9'; p++) {
            if (++digits > 3)
                return false; /* before the value can overflow */
            value = value * 10 + (*p - '0');
        }
        if (!digits || value > 255)
            return false;
        parts++;
        if (*p == '.')
            p++;
        else if (*p)
            return false;
        else
            break;
        if (!*p)
            return false; /* a trailing dot */
    }
    return parts == 4;
}

/* "http://user@nas:8989/sonarr" -> "nas"; "http://[::1]:8989" -> "::1". */
static char *url_host(const char *url)
{
    if (!url)
        return NULL;
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char *end = p + strcspn(p, "/?#");
    const char *at = memchr(p, '@', (size_t)(end - p));
    if (at)
        p = at + 1;
    if (*p == '[') {
        const char *close = memchr(p, ']', (size_t)(end - p));
        return close && close > p + 1 ? bs_xstrndup(p + 1, (size_t)(close - p - 1)) : NULL;
    }
    const char *colon = memchr(p, ':', (size_t)(end - p));
    if (colon)
        end = colon;
    return end > p ? bs_xstrndup(p, (size_t)(end - p)) : NULL;
}

void bs_path_suggest_hosts(const bs_config *config, bs_ptr_list *hosts)
{
    const char *urls[] = {config->sonarr.url, config->radarr.url};
    for (size_t i = 0; i < 2; i++) {
        char *host = url_host(urls[i]);
        if (!host)
            continue;
        bool dup = false;
        for (size_t j = 0; j < hosts->count && !dup; j++)
            dup = bs_strcasecmp(hosts->items[j], host) == 0;
        if (dup)
            free(host);
        else
            bs_ptr_list_push(hosts, host);
    }
}

/* ---- The search -------------------------------------------------------------- */

/* Tries `dir` against every root folder still unmatched. `drive` is the
 * label of the root it is under, or NULL. */
static void try_dir(bs_path_suggestions *s, const bs_fs_port *fs, const char *dir, const char *name,
                    const char *drive)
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
        if (it->to && drive)
            it->drive = bs_xstrdup(drive);
    }
}

/* The as-is check: a root folder that is already the same path on this
 * machine, checked the way the search checks a folder (its sample file, or
 * the folder itself when it has no files). */
static void check_as_is(bs_path_suggestions *s, const bs_fs_port *fs)
{
    for (size_t i = 0; i < s->count; i++) {
        bs_path_suggestion *it = &s->items[i];
        char *from = bs_path_internal(fs->path_style, it->from);
        if (bs_path_is_absolute(fs->path_style, from)) {
            char *target = it->sample ? bs_path_join(fs->path_style, from, it->looked_for) : bs_xstrdup(from);
            bs_fs_stat st;
            if (fs->stat(fs->self, target, &st) == 0 && st.is_dir == !it->sample) {
                it->to = bs_xstrdup(from);
                it->as_is = true;
            }
            free(target);
        }
        free(from);
    }
}

typedef struct queued_dir {
    char *path;
    int depth;
    size_t root; /* index into s->searched */
} queued_dir;

/* One breadth-first search with every reachable root at depth 0, under a
 * single BS_PATHS_SEARCH_MAX_DIRS cap. */
static void search_roots(bs_path_suggestions *s, const bs_fs_port *fs, const bool *reachable)
{
    size_t cap = 64, head = 0, tail = 0, listed = 0;
    queued_dir *queue = bs_xmalloc(cap * sizeof *queue);
    for (size_t r = 0; r < s->searched.count; r++) {
        if (!reachable[r])
            continue;
        if (tail == cap)
            queue = bs_xrealloc(queue, (cap *= 2) * sizeof *queue);
        queue[tail++] = (queued_dir){bs_xstrdup(s->searched.items[r].path), 0, r};
    }
    while (head < tail && !all_found(s)) {
        queued_dir d = queue[head++];
        const bs_share_root *root = &s->searched.items[d.root];
        const char *slash = strrchr(d.path, '/');
        try_dir(s, fs, d.path, d.depth > 0 && slash ? slash + 1 : NULL, root->label);
        if (d.depth < BS_PATHS_SEARCH_MAX_DEPTH && !all_found(s)) {
            if (listed++ >= BS_PATHS_SEARCH_MAX_DIRS) {
                s->search_cut_short = true;
                free(d.path);
                break;
            }
            char **names = NULL;
            size_t count = 0;
            int err = fs->list_subdirs(fs->self, d.path, &names, &count);
            if (err && d.depth == 0)
                root_problem(s, fs, root, err); /* once: a root is listed once */
            for (size_t i = 0; !err && i < count; i++) {
                if (names[i][0] == '.') { /* .snapshot and friends */
                    free(names[i]);
                    continue;
                }
                if (tail == cap)
                    queue = bs_xrealloc(queue, (cap *= 2) * sizeof *queue);
                queue[tail++] = (queued_dir){bs_path_join(fs->path_style, d.path, names[i]), d.depth + 1, d.root};
                free(names[i]);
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
                                     const bs_share_roots *roots)
{
    bs_path_suggestions *s = bs_xcalloc(1, sizeof *s);
    merge_roots(fs->path_style, roots, &s->searched);

    /* A root that can't be opened is one problem line (or a skip note, for
     * one bigscreen found itself); the rest are still searched. */
    bool *reachable = bs_xcalloc(s->searched.count + 1, sizeof *reachable);
    for (size_t r = 0; r < s->searched.count; r++) {
        bs_fs_stat st;
        int err = fs->stat(fs->self, s->searched.items[r].path, &st);
        reachable[r] = !err && st.is_dir;
        if (!reachable[r])
            root_problem(s, fs, &s->searched.items[r], err);
    }

    bs_source_client sonarr = bs_sonarr_client(http, &config->sonarr);
    bs_source_client radarr = bs_radarr_client(http, &config->radarr);
    add_source(s, &sonarr, BS_SOURCE_SONARR);
    add_source(s, &radarr, BS_SOURCE_RADARR);
    check_as_is(s, fs);
    if (!all_found(s)) {
        if (!s->searched.count)
            problem(s, bs_xstrdup(fs->path_style == BS_PATH_WINDOWS
                                      ? "No mapped drive or share was found to search. Pass the drive or share the "
                                        "Media Share is on with --share-root, such as Z: or \\\\nas\\media."
                                      : "No share root was found to search. Pass the folder the Media Share is "
                                        "mounted under with --share-root."));
        search_roots(s, fs, reachable);
    }
    free(reachable);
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
        free(it->drive);
    }
    free(s->items);
    bs_share_roots_clear(&s->searched);
    bs_ptr_list_clear(&s->problems, free);
    bs_ptr_list_clear(&s->skipped, free);
    free(s);
}
