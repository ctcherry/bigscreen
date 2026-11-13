/*
 * `bigscreen paths`: suggests a [[path_map]] rule for every Sonarr and
 * Radarr root folder. It asks each Catalog Source for its root folders and
 * one sample file per root folder. A root folder that is already the same
 * path on this machine is found first (the as-is check) and gets an
 * identity rule (from = to), because Path Mapping never passes a path through.
 * The rest are
 * searched for under the share roots: one breadth-first search with every
 * root at depth 0, so the shallowest match wins, for a folder holding the
 * same trailing path components as the sample. A root folder with no files
 * yet is matched by its folder name instead. It never writes the config.
 *
 * The candidate share roots come from the platform (share_roots_os.h):
 * --share-root, else /var/mnt on Linux, or the mapped drives and the
 * sources' hosts' shares on Windows. The policy is here: merging duplicates
 * by UNC, the order, and the search.
 *
 * A root bigscreen found on its own (a mapped or remembered drive, a share
 * on a source's host) that can't be opened is only skipped, with a note:
 * hosts list shares the account may not read. A root the admin named with
 * --share-root, or a folder root (/var/mnt), that can't be opened is a
 * problem, and `paths` exits 1.
 */
#ifndef BS_PATH_SUGGEST_H
#define BS_PATH_SUGGEST_H

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"
#include "core/ports.h"
#include "core/util.h"

/* Where a candidate share root came from; also its place in the search
 * order (folders, then connected drives by letter, then remembered drives
 * by letter, then host shares). */
typedef enum bs_share_root_kind {
    BS_SHARE_ROOT_FOLDER,     /* --share-root, or Linux's /var/mnt: kept in order */
    BS_SHARE_ROOT_DRIVE,      /* a connected mapped drive, searched through its UNC */
    BS_SHARE_ROOT_REMEMBERED, /* a remembered (disconnected) mapped drive, through its UNC */
    BS_SHARE_ROOT_HOST_SHARE, /* a share on a Catalog Source's host: kept in order */
} bs_share_root_kind;

typedef struct bs_share_root {
    bs_share_root_kind kind;
    bool given; /* named with --share-root (share_roots_os.h sets it) */
    char *path;  /* the core's form: "/var/mnt", "//nas/media", "D:/Media" */
    char *label; /* "Z:" for a mapped drive, else NULL */
} bs_share_root;

typedef struct bs_share_roots {
    bs_share_root *items;
    size_t count;
} bs_share_roots;

/* Copies path and label (label may be NULL). */
void bs_share_roots_add(bs_share_roots *roots, bs_share_root_kind kind, const char *path, const char *label);
void bs_share_roots_clear(bs_share_roots *roots);

/* "vault" from "vault.lan." or "vault", the server name Windows users give
 * an SMB host; NULL for an empty first label. Free it. */
char *bs_host_first_label(const char *name);
/* Is `host` an IPv4 or IPv6 literal ("192.0.2.20", "::1"), not a name? */
bool bs_host_is_ip_literal(const char *host);

/* The hosts in the Sonarr and Radarr URLs ("nas", "localhost",
 * "192.168.1.5"), Sonarr's first, without duplicates. char *; clear with
 * bs_ptr_list_clear(hosts, free). */
void bs_path_suggest_hosts(const bs_config *config, bs_ptr_list *hosts);

typedef struct bs_path_suggestion {
    bs_source_scope source; /* BS_SOURCE_SONARR or BS_SOURCE_RADARR */
    char *root_folder;      /* as the Catalog Source reports it */
    char *from;             /* root_folder without a trailing separator */
    char *sample;           /* the sample file as reported, or NULL */
    char *looked_for;       /* sample's path below the root folder, or its folder name */
    char *to;               /* the matching folder, or NULL */
    bool by_name;           /* matched by folder name only (no files yet) */
    bool as_is;             /* the same path on this machine: the rule maps it to itself */
    char *drive;            /* found under a mapped drive: its label ("Z:"), else NULL */
} bs_path_suggestion;

typedef struct bs_path_suggestions {
    bs_path_suggestion *items;
    size_t count;
    bs_share_roots searched; /* the roots, merged and in search order */
    bs_ptr_list problems;    /* char *: one sentence per source or share problem */
    bs_ptr_list skipped;     /* char *: one note per found root that can't be opened */
    bool search_cut_short;   /* gave up after BS_PATHS_SEARCH_MAX_DIRS folders */
} bs_path_suggestions;

/* Never returns NULL. `roots` is the platform's list (or --share-root). */
bs_path_suggestions *bs_path_suggest(const bs_config *config, const bs_fs_port *fs, const bs_http_port *http,
                                     const bs_share_roots *roots);
void bs_path_suggestions_free(bs_path_suggestions *suggestions);

#endif
