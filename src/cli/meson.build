# The Supervisor (supervisor.c): libc and the display library only, so a
# plain launch can fork before SDL, GL or libmpv are initialised. Its own
# library so tests/cli/ can run it around a fake app.
bigscreen_supervisor = static_library('bigscreen_supervisor',
  files('supervisor.c'),
  include_directories: src_inc,
  dependencies: [display_dep, osfile_dep],
)

supervisor_dep = declare_dependency(
  link_with: bigscreen_supervisor,
  include_directories: src_inc,
  dependencies: [display_dep, osfile_dep],
)

bigscreen_exe = executable('bigscreen',
  files('main.c', 'cli.c'),
  include_directories: src_inc,
  dependencies: [supervisor_dep, raise_dep, platform_dep, http_curl_dep, ui_dep, display_port_dep],
  c_args: [
    '-DBS_VERSION="' + meson.project_version() + '"',
    '-DBS_DATADIR="' + bs_data_dir + '"',
    # Dev builds run from the build tree and find the font in the sources.
    '-DBS_SOURCE_ASSETS_DIR="' + (meson.project_source_root() / 'assets') + '"',
  ],
  install: true,
)
