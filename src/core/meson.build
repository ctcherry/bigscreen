# The headless core. Allowed dependencies: libc, SQLite, tomlc17, yyjson
# (and later utf8proc). Never SDL, GL, libmpv, libcurl or Wayland: those
# belong to adapters in src/platform/ behind the ports in ports.h.
core_sources = files(
  'action.c',
  'catalog_sync.c',
  'config.c',
  'config_template.c',
  'core.c',
  'diag.c',
  'duration.c',
  'library.c',
  'log.c',
  'paths.c',
  'ports.c',
  'screen_model.c',
  'startup.c',
  'timefmt.c',
  'util.c',
  'screens/movies_grid.c',
  'screens/screens.c',
  'sources/radarr_movie.c',
  'store/catalog.c',
  'store/catalog_migrations.c',
  'store/db.c',
  'store/state.c',
  'store/state_migrations.c',
)

core_deps = [sqlite_dep, tomlc17_dep, yyjson_dep]

bigscreen_core = static_library('bigscreen_core', core_sources,
  include_directories: src_inc,
  dependencies: core_deps,
)

core_dep = declare_dependency(
  link_with: bigscreen_core,
  include_directories: src_inc,
  dependencies: core_deps,
)
