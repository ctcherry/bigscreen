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
# The window, GL and text (src/ui/ only).
m_dep = cc.find_library('m', required: false)
sdl3_dep = dependency('sdl3', version: '>= 3.4')
epoxy_dep = dependency('epoxy')
harfbuzz_dep = dependency('harfbuzz')
freetype_dep = dependency('freetype2')
wayland_client_dep = dependency('wayland-client')
# The Player (src/ui/player_mpv.c): libmpv's client and render API. 2.5 is
# the dev box's, the Flatpak ships 2.6; use nothing newer than 2.5.
mpv_dep = dependency('mpv', version: '>= 2.5')
png_dep = dependency('libpng')
# The Artwork Pipeline (src/platform/artwork*.c).
jpeg_dep = dependency('libjpeg')
webp_dep = dependency('libwebp')
threads_dep = dependency('threads')

# Shipped data (the Inter font). Installed under <datadir>/bigscreen; a dev
# build finds it in the source tree instead (see find_font_dir in src/cli/cli.c).
bs_data_dir = get_option('prefix') / get_option('datadir') / 'bigscreen'
install_data(
  files('assets/fonts/Inter-Regular.ttf', 'assets/fonts/Inter-Medium.ttf',
        'assets/fonts/Inter-SemiBold.ttf', 'assets/fonts/OFL.txt'),
  install_dir: bs_data_dir / 'fonts',
)

src_inc = include_directories('src')

# The headless core: all product behaviour. It must never depend on SDL, GL
# or libmpv; it reaches the outside world only through its ports.
subdir('src/core')
# The Display Mode Switcher's Wayland library (wayland-client only).
subdir('src/display')
# Real port adapters (POSIX filesystem, clock, log sink, ...).
subdir('src/platform')
# The Platform Loop and Renderer (SDL3, GL, HarfBuzz, Wayland).
subdir('src/ui')
# The `bigscreen` binary.
subdir('src/cli')

subdir('tests')
