project('bigscreen', 'c',
  version: '0.1.0',
  meson_version: '>= 1.4',
  default_options: [
    'c_std=c17',
    'warning_level=2',   # -Wall -Wextra
    'werror=true',       # dev build; packagers may pass -Dwerror=false
    'buildtype=debug',
  ],
)

cc = meson.get_compiler('c')
add_project_arguments(
  cc.get_supported_arguments([
    '-D_GNU_SOURCE',
    '-Wshadow',
    '-Wstrict-prototypes',
    '-Wmissing-prototypes',
    '-Wvla',
    '-Wno-unused-parameter',
  ]),
  language: 'c',
)

sqlite_dep = dependency('sqlite3')
tomlc17_dep = dependency('tomlc17')
# System yyjson when present, else the WrapDB subproject.
yyjson_dep = dependency('yyjson', version: '>= 0.10')
utf8proc_dep = dependency('libutf8proc')
curl_dep = dependency('libcurl')

src_inc = include_directories('src')

# The headless core: all product behaviour. It must never depend on SDL, GL
# or libmpv; it reaches the outside world only through its ports.
subdir('src/core')
# Real port adapters (POSIX filesystem, clock, log sink, ...).
subdir('src/platform')
# The `bigscreen` binary.
subdir('src/cli')

subdir('tests')
