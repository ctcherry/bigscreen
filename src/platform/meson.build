# POSIX-only adapters. Adapters with heavy dependencies (libcurl HTTP,
# libmpv Player, Wayland Display Mode Switcher, SDL loop and renderer) go in
# their own static libraries here so core tests never link them.
bigscreen_platform = static_library('bigscreen_platform',
  files('clock_posix.c', 'fs_posix.c', 'log_sink.c'),
  include_directories: src_inc,
  dependencies: core_dep,
)

platform_dep = declare_dependency(
  link_with: bigscreen_platform,
  include_directories: src_inc,
  dependencies: core_dep,
)

# The Catalog Source HTTP port over libcurl, kept apart so core tests never
# link libcurl.
bigscreen_http_curl = static_library('bigscreen_http_curl',
  files('http_curl.c'),
  include_directories: src_inc,
  dependencies: [core_dep, curl_dep],
)

http_curl_dep = declare_dependency(
  link_with: bigscreen_http_curl,
  include_directories: src_inc,
  dependencies: [core_dep, curl_dep],
)
