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
