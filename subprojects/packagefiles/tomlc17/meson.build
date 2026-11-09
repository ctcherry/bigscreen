# Meson build for tomlc17 (MIT, see LICENSE in the upstream tarball).
# Upstream ships only a Makefile; this builds the single-file parser as a
# static library for bigscreen.
project('tomlc17', 'c',
  version: 'R261003',
  license: 'MIT',
  license_files: ['LICENSE'],
  default_options: ['c_std=c17', 'warning_level=0', 'werror=false'],
)

tomlc17_lib = static_library('tomlc17', 'src/tomlc17.c',
  include_directories: include_directories('src'),
  pic: true,
)

tomlc17_dep = declare_dependency(
  link_with: tomlc17_lib,
  include_directories: include_directories('src'),
)
meson.override_dependency('tomlc17', tomlc17_dep)
