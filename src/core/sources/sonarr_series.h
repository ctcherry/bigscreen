/*
 * Sonarr's Series and Episodes: the /series reply and each Series'
 * /episode?seriesId=N&includeEpisodeFile=true reply (both fetched through
 * sonarr.h), parsed into records plus each record's raw JSON (so later
 * features, such as track languages from mediaInfo, need no new fetch).
 *
 * Outside ids (the keys state.db remembers):
 *   Series   "tvdb:<seriesTvdbId>". Series without a tvdbId are skipped,
 *            because nothing could be remembered about them.
 *   Episode  "tvdb:<seriesTvdbId>:ep:<episodeTvdbId>", or, when Sonarr has
 *            no tvdbId for the Episode, the fallback
 *            "tvdb:<seriesTvdbId>:s<SS>e<EE>" (two digits at least). An
 *            Episode key always starts with its Series key and a ':'.
 *
 * A multi-episode file is one episodeFileId shared by several Episodes; the
 * file itself is listed once per reply.
 */
#ifndef BS_SONARR_SERIES_H
#define BS_SONARR_SERIES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct bs_series {
    char *key;          /* "tvdb:<id>" */
    int64_t sonarr_id;  /* Sonarr's internal id: changes on re-add */
    int64_t tvdb_id;
    char *title;
    char *sort_title;   /* Sonarr's sortTitle, or the title */
    char *alternate_titles_json; /* JSON array of strings, "[]" when none */
    int year;           /* 0 = unknown */
    char *overview;     /* NULL = none */
    int runtime_min;    /* 0 = unknown */
    double rating;      /* Sonarr's; < 0 = none */
    char *genres_json;  /* JSON array of strings */
    char *certification; /* NULL = none */
    char *network;      /* NULL = none */
    char *status;       /* "continuing", "ended", ...; NULL = unknown */
    bool monitored;
    /* What the light sync compares to decide whether to re-fetch the
     * Episodes: the Sonarr id plus the Series' and each Season's
     * statistics, as JSON text. */
    char *stats;
    /* Image tokens (the lastWrite/h query value; "" when the URL has none),
     * NULL when Sonarr has no such image. */
    char *poster_token;
    char *fanart_token;
    char *clearlogo_token;
    char *raw_json;
    /* statistics.episodeFileCount: how many Episode files Sonarr says it
     * has; -1 = not reported. An Episode list with none of them is taken
     * as incomplete (bs_sync_sonarr_episodes_apply). */
    int64_t file_count;
} bs_series;

typedef struct bs_series_list {
    bs_series *items;
    size_t count;
} bs_series_list;

void bs_series_free(bs_series *series);
void bs_series_list_clear(bs_series_list *list);

typedef struct bs_episode {
    char *key;          /* outside id, see above */
    char *fallback_key; /* "tvdb:<series>:s<SS>e<EE>", whatever `key` is */
    int64_t sonarr_id;
    int64_t tvdb_id;    /* 0 = none */
    int season;         /* 0 = specials */
    int number;
    char *title;        /* NULL = none */
    char *air_date;     /* "2025-01-10" as Sonarr writes it (the network's date); NULL = unknown */
    int64_t air_ms;     /* airDateUtc as epoch ms; -1 = unknown */
    int runtime_min;    /* 0 = unknown */
    char *overview;     /* NULL = none */
    bool monitored;
    int64_t file_id;    /* episodeFileId; 0 = no file */
    char *raw_json;     /* the Episode without its episodeFile */
} bs_episode;

typedef struct bs_episode_file {
    int64_t sonarr_id;
    char *path;          /* as Sonarr reports it (before Path Mapping) */
    int64_t size;
    int64_t date_added_ms; /* -1 = unknown */
    char *raw_json;
} bs_episode_file;

/* One Series' Episodes and the files they are on. */
typedef struct bs_episode_list {
    char *series_key;
    bs_episode *items;
    size_t count;
    bs_episode_file *files;
    size_t file_count;
    bool files_sorted;  /* files are ordered by sonarr_id, no id twice */
} bs_episode_list;

void bs_episode_list_clear(bs_episode_list *list);
/* The file an Episode is on, or NULL. */
const bs_episode_file *bs_episode_list_file(const bs_episode_list *list, int64_t file_id);

/* Parses a /series body. On failure returns false and sets *error (free
 * it); *out is left empty. */
bool bs_sonarr_parse_series(const char *json, size_t len, bs_series_list *out, char **error);
/* Parses one Series' /episode body. Episodes with a Season or episode
 * number missing are skipped. Same failure contract. */
bool bs_sonarr_parse_episodes(const char *json, size_t len, const char *series_key, bs_episode_list *out,
                              char **error);

#endif
