# The watcher (watcher.h) is platform-private. On Linux it is the
# Supervisor (watcher_linux.c): libc, the instance layer and the display
# library only, so a plain launch can fork before SDL, GL or libmpv are
# initialised. Its own library so tests/cli/ can run it around a fake app.
# Windows has no watcher (ADR 0011).
if host_machine.system() == 'linux'
  bigscreen_watcher = static_library('bigscreen_watcher',
    files('watcher_linux.c'),
    include_directories: src_inc,
    dependencies: [instance_dep, display_dep],
  )

  watcher_dep = declare_dependency(
    link_with: bigscreen_watcher,
    include_directories: src_inc,
    dependencies: [instance_dep, display_dep],
  )
endif

bigscreen_exe = executable('bigscreen',
  files('main.c', 'cli.c'),
  include_directories: src_inc,
  dependencies: [watcher_dep, instance_dep, platform_dep, http_curl_dep, ui_dep, display_port_dep],
  c_args: [
    '-DBS_VERSION="' + meson.project_version() + '"',
    '-DBS_DATADIR="' + bs_data_dir + '"',
    # Dev builds run from the build tree and find the font in the sources.
    '-DBS_SOURCE_ASSETS_DIR="' + (meson.project_source_root() / 'assets') + '"',
  ],
  install: true,
)
