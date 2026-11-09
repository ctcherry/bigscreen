# The headless core. Allowed dependencies: libc, SQLite, tomlc17 (and later
# yyjson, utf8proc). Never SDL, GL, libmpv, libcurl or Wayland: those belong
# to adapters in src/platform/ behind the ports in ports.h.
core_sources = files(
  'config.c',
  'config_template.c',
  'core.c',
  'diag.c',
  'duration.c',
  'log.c',
  'paths.c',
  'ports.c',
  'startup.c',
  'util.c',
  'screens/screens.c',
  'store/catalog_migrations.c',
  'store/db.c',
  'store/state_migrations.c',
)

core_deps = [sqlite_dep, tomlc17_dep]

bigscreen_core = static_library('bigscreen_core', core_sources,
  include_directories: src_inc,
  dependencies: core_deps,
)

core_dep = declare_dependency(
  link_with: bigscreen_core,
  include_directories: src_inc,
  dependencies: core_deps,
)
