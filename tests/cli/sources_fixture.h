/*
 * Shared setup for the CLI tests that talk to Catalog Sources: a fake
 * Sonarr and Radarr with a healthy Library, and a temp Media Share tree
 * holding their files under share/nas/Public/{TV,Movies}.
 */
#ifndef BS_TEST_SOURCES_FIXTURE_H
#define BS_TEST_SOURCES_FIXTURE_H

#include <stdlib.h>

#include "cli_harness.h"

typedef struct sources_fixture {
    cli_env *env;
    cli_source *sonarr;
    cli_source *radarr;
    char *share;  /* root/share */
    char *tv;     /* root/share/nas/Public/TV */
    char *movies; /* root/share/nas/Public/Movies */
} sources_fixture;

static inline void sources_fixture_init(sources_fixture *f)
{
    f->env = cli_env_new();
    f->sonarr = cli_source_start(f->env, "a1b2c3d4e5f60718293a4b5c6d7e8f90");
    f->radarr = cli_source_start(f->env, "0f9e8d7c6b5a49382716f5e4d3c2b1a0");
    cli_source_route(f->sonarr, "/api/v3/system/status", 200, "{\"appName\":\"Sonarr\",\"version\":\"4.0.20.1\"}");
    cli_source_route(f->radarr, "/api/v3/system/status", 200, "{\"appName\":\"Radarr\",\"version\":\"6.4.4.1\"}");
    cli_source_route(f->sonarr, "/api/v3/rootfolder", 200, "[{\"id\":1,\"path\":\"/tv/\",\"accessible\":true}]");
    cli_source_route(f->radarr, "/api/v3/rootfolder", 200, "[{\"id\":1,\"path\":\"/movies/\",\"accessible\":true}]");
    cli_source_route(f->sonarr, "/api/v3/series", 200,
                     "[{\"id\":9,\"title\":\"Bluey\",\"path\":\"/tv/Bluey\",\"statistics\":{\"episodeFileCount\":1}}]");
    cli_source_route(f->sonarr, "/api/v3/episodefile?seriesId=9", 200,
                     "[{\"id\":1,\"seriesId\":9,\"path\":\"/tv/Bluey/Season 1/Bluey - S01E01.mkv\"}]");
    cli_source_route(f->radarr, "/api/v3/movie", 200,
                     "[{\"id\":2,\"tmdbId\":438631,\"title\":\"Dune\",\"hasFile\":true,"
                     "\"movieFile\":{\"path\":\"/movies/Dune (2021)/Dune (2021).mkv\"}}]");
    free(cli_env_write(f->env, "share/nas/Public/TV/Bluey/Season 1/Bluey - S01E01.mkv", "video", 0644));
    free(cli_env_write(f->env, "share/nas/Public/Movies/Dune (2021)/Dune (2021).mkv", "video", 0644));
    free(cli_env_mkdir(f->env, "share/nas/Public/Music/Album"));
    f->share = bs_path_join(cli_path_style(), f->env->root, "share");
    f->tv = bs_path_join(cli_path_style(), f->env->root, "share/nas/Public/TV");
    f->movies = bs_path_join(cli_path_style(), f->env->root, "share/nas/Public/Movies");
}

/* The [sonarr]/[radarr] sections pointing at the fakes, with the given keys. */
static inline char *sources_fixture_sections(const sources_fixture *f, const char *sonarr_key, const char *radarr_key)
{
    return bs_xasprintf("[sonarr]\nurl = \"%s\"\napi_key = \"%s\"\n[radarr]\nurl = \"%s\"\napi_key = \"%s\"\n",
                        cli_source_url(f->sonarr), sonarr_key, cli_source_url(f->radarr), radarr_key);
}

static inline void sources_fixture_free(sources_fixture *f)
{
    cli_env_free(f->env);
    free(f->share);
    free(f->tv);
    free(f->movies);
}

#endif
