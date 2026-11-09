bigscreen_exe = executable('bigscreen',
  files('main.c', 'cli.c'),
  include_directories: src_inc,
  dependencies: [platform_dep, http_curl_dep, ui_dep, display_port_dep],
  c_args: [
    '-DBS_VERSION="' + meson.project_version() + '"',
    '-DBS_DATADIR="' + bs_data_dir + '"',
    # Dev builds run from the build tree and find the font in the sources.
    '-DBS_SOURCE_ASSETS_DIR="' + (meson.project_source_root() / 'assets') + '"',
  ],
  install: true,
)
