# The headless core. Allowed dependencies: libc, SQLite, tomlc17, yyjson,
# utf8proc. Never SDL, GL, libmpv, libcurl or Wayland: those belong
# to adapters in src/platform/ behind the ports in ports.h.
core_sources = files(
  'action.c',
  'artwork.c',
  'catalog_sync.c',
  'check_steps.c',
  'config.c',
  'config_template.c',
  'core.c',
  'diag.c',
  'display_rules.c',
  'duration.c',
  'media_facts.c',
  'info_rules.c',
  'home_rules.c',
  'library.c',
  'library_unplayable.c',
  'failure.c',
  'fs_errors.c',
  'file_check.c',
  'log.c',
  'menu.c',
  'path_map.c',
  'path_suggest.c',
  'playback.c',
  'playback_switch.c',
  'playback_loss.c',
  'playback_presenting.c',
  'playback_overlay.c',
  'playback_info.c',
  'playback_tracks.c',
  'playback_failures.c',
  'playback_autoplay.c',
  'ports.c',
  'rail.c',
  'screen_model.c',
  'search_index.c',
  'startup.c',
  'timefmt.c',
  'track_rules.c',
  'watch_rules.c',
  'background_checks.c',
  'input_mapper.c',
  'help.c',
  'pad_mapper.c',
  'device_input.c',
  'edge_scroll.c',
  'notices.c',
  'screens/error_page.c',
  'screens/library_wait.c',
  'screens/notices_page.c',
  'screens/exit_confirm.c',
  'screens/home.c',
  'screens/menu.c',
  'screens/movie_page.c',
  'screens/playback.c',
  'screens/search.c',
  'screens/track_picker.c',
  'screens/poster_grid.c',
  'screens/series_page.c',
  'screens/title_model.c',
  'screens/screens.c',
  'source_checks.c',
  'sources/client.c',
  'sources/radarr.c',
  'sources/radarr_movie.c',
  'sources/record_json.c',
  'sources/sample_files.c',
  'sources/sonarr.c',
  'sources/sonarr_series.c',
  'store/catalog.c',
  'store/catalog_migrations.c',
  'store/db.c',
  'store/state.c',
  'store/state_migrations.c',
  'sync_runner.c',
)

# The folder rule (paths.c) and the helpers under it (util.c): libc only,
# so the instance layer and the Supervisor, which must not bring the rest
# of the core, find the log and the display-mode marker by the app's own
# rule (ADR 0006, ADR 0012; code review XC-11, PL-19).
bigscreen_core_paths = static_library('bigscreen_core_paths', files('paths.c', 'util.c'),
  include_directories: src_inc,
  c_args: ['-U_GNU_SOURCE'],
)

core_paths_dep = declare_dependency(
  link_with: bigscreen_core_paths,
  include_directories: src_inc,
)

core_deps = [core_paths_dep, sqlite_dep, tomlc17_dep, yyjson_dep, utf8proc_dep, m_dep]

# The build line (core/build_info.h): the version, the commit BUILD.txt
# states and the day it was built (meson/build-commit.sh, ticket 58), and
# the Meson build type (BT-1). --version prints it, the first log line
# starts with it and the keys overlay shows it (ticket 164), all from one
# function, so the three can't differ. The Meson build type (debug,
# debugoptimized, release, ...) lets a debug build on the PC be told from
# an optimised one; a hand-set optimisation level makes it "custom", and
# then the level is named too.
build_type = get_option('buildtype')
if build_type == 'custom'
  build_type = 'custom -O' + get_option('optimization')
endif
build_type_arg = '-DBS_BUILD_TYPE="' + build_type + '"'
# Run on every build; the header changes only when the commit or the date
# do, and only build_info.c includes it.
build_info_h = custom_target('bs_build_info.h',
  output: 'bs_build_info.h',
  command: [files('../../meson/build-commit.sh'), meson.project_source_root(), '@OUTPUT@'],
  build_always_stale: true,
)
# Its own library, so the version and build type defines reach only it.
bigscreen_build_info = static_library('bigscreen_build_info', [files('build_info.c'), build_info_h],
  include_directories: src_inc,
  c_args: ['-U_GNU_SOURCE', '-DBS_VERSION="' + meson.project_version() + '"', build_type_arg],
)

bigscreen_core = static_library('bigscreen_core', core_sources,
  include_directories: src_inc,
  dependencies: core_deps,
  # Strict ISO C17 (ADR 0012): any POSIX/GNU-only libc call fails to compile.
  c_args: ['-U_GNU_SOURCE'],
)

core_dep = declare_dependency(
  link_with: [bigscreen_core, bigscreen_build_info],
  include_directories: src_inc,
  dependencies: core_deps,
)
