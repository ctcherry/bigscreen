bigscreen_exe = executable('bigscreen',
  files('main.c', 'cli.c'),
  include_directories: src_inc,
  dependencies: [platform_dep, http_curl_dep],
  c_args: ['-DBS_VERSION="' + meson.project_version() + '"'],
  install: true,
)
