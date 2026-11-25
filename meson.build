project('bigscreen', 'c',
  version: '0.4.1-dev',
  license: 'GPL-3.0-or-later',
  license_files: 'LICENSE',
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
    '-Wformat=2',
    '-Wundef',
    '-Wwrite-strings',
    '-Wnull-dereference',
    '-Wno-unused-parameter',
    # Hardening; the Flatpak gets these from the SDK's CFLAGS too, a plain
    # `meson setup` and the Windows build only from here (and the cross file).
    '-fstack-protector-strong',
  ]),
  language: 'c',
)
# _FORTIFY_SOURCE only works with optimisation (glibc warns, and -Werror
# fails, without it). Left alone when CFLAGS or the compiler already set a
# level, as the Flatpak SDK does (3): redefining it would warn, and 2 would
# be a downgrade.
if get_option('optimization') not in ['plain', '0'] and \
   cc.get_define('_FORTIFY_SOURCE', args: ['-O2']) == ''
  add_project_arguments('-D_FORTIFY_SOURCE=2', language: 'c')
endif

# The fuzz targets (tests/fuzz/, -Dfuzz=true; see tools/fuzz.sh): every
# library gets libFuzzer's coverage instrumentation, the targets link its
# runtime. Pair it with -Db_sanitize=address,undefined.
if get_option('fuzz')
  if cc.get_id() != 'clang'
    error('-Dfuzz=true needs clang with libFuzzer (CC=/usr/bin/clang; see tools/fuzz.sh)')
  endif
  add_project_arguments('-fsanitize=fuzzer-no-link', language: 'c')
endif

# One branch on the host OS (ADR 0012). Linux is the reference build and uses
# system libraries. Windows is cross-built with llvm-mingw (meson/cross/,
# see docs/development.md): the libraries below come from the WrapDB wraps in
# subprojects/ as static subprojects (the cross file sets forcefallback),
# and SDL3, libepoxy and libmpv from the prefix packaging/windows/build-deps.sh
# makes. The options below apply only to those subprojects.
host_system = host_machine.system()
if host_system == 'windows'
  # Control Flow Guard: compiled-in checks plus the PE load-config table.
  # The cross file passes the same to the subprojects.
  add_project_arguments(cc.get_supported_arguments('-mguard=cf'), language: 'c')
  add_project_link_arguments(cc.get_supported_link_arguments('-mguard=cf'),
                             language: 'c')
  # Their code, their warnings: our -Werror would otherwise reach them.
  wrap_options = ['werror=false']
  # zlib is only pulled in by curl and libpng; ask for it first so it gets
  # wrap_options too.
  dependency('zlib', default_options: wrap_options)
  curl_options = wrap_options + [
    'schannel=enabled', 'ssl=enabled', 'openssl=disabled',
    'tool=disabled', 'tests=disabled', 'unittests=disabled',
    'psl=disabled', 'brotli=disabled', 'zstd=disabled', 'idn=disabled',
    'http2=disabled', 'ssh=disabled', 'ldap=disabled', 'ldaps=disabled',
  ]
  # As harfbuzz asks for it: without harfbuzz, which would pull in glib.
  freetype_options = wrap_options + ['harfbuzz=disabled']
  harfbuzz_options = wrap_options + [
    'freetype=enabled',
    'tests=disabled', 'utilities=disabled', 'docs=disabled',
    'glib=disabled', 'gobject=disabled', 'cairo=disabled',
    'icu=disabled', 'chafa=disabled', 'introspection=disabled',
  ]
else
  wrap_options = []
  curl_options = []
  freetype_options = []
  harfbuzz_options = []
  # Wayland (the UI's xdg-activation and src/display/) is Linux-only.
  wayland_client_dep = dependency('wayland-client')

  # Shipped data (the Inter font). Installed under <datadir>/bigscreen; a dev
  # build finds it in the source tree instead (see find_font_dir in src/cli/cli.c).
  # Windows puts fonts/ beside the exe instead (src/cli/meson.build).
  bs_data_dir = get_option('prefix') / get_option('datadir') / 'bigscreen'
  install_data(
    files('assets/fonts/Inter-Regular.ttf', 'assets/fonts/Inter-Medium.ttf',
          'assets/fonts/Inter-SemiBold.ttf', 'assets/fonts/OFL.txt'),
    install_dir: bs_data_dir / 'fonts',
  )
endif

sqlite_dep = dependency('sqlite3', default_options: wrap_options)
tomlc17_dep = dependency('tomlc17', default_options: wrap_options)
# System yyjson when present, else the WrapDB subproject.
yyjson_dep = dependency('yyjson', version: '>= 0.10', default_options: wrap_options)
utf8proc_dep = dependency('libutf8proc', default_options: wrap_options)
curl_dep = dependency('libcurl', default_options: curl_options)
# The window, GL and text (src/ui/ only).
m_dep = cc.find_library('m', required: false)
sdl3_dep = dependency('sdl3', version: '>= 3.4')
epoxy_dep = dependency('epoxy')
png_dep = dependency('libpng', default_options: wrap_options)
freetype_dep = dependency('freetype2', default_options: freetype_options)
harfbuzz_dep = dependency('harfbuzz', default_options: harfbuzz_options)
# The Player (src/ui/player_mpv.c): libmpv's client and render API. 2.5 is
# the dev box's, the Flatpak ships 2.6; use nothing newer than 2.5.
mpv_dep = dependency('mpv', version: '>= 2.5')
# The Artwork Pipeline (src/platform/artwork*.c).
jpeg_dep = dependency('libjpeg', default_options: wrap_options)
webp_dep = dependency('libwebp', default_options: wrap_options)
threads_dep = dependency('threads')

src_inc = include_directories('src')

# The headless core: all product behaviour. It must never depend on SDL, GL
# or libmpv; it reaches the outside world only through its ports.
subdir('src/core')
# Platform file I/O (osfile.h): every file written outside the core.
subdir('src/osfile')
# The Display library: the shared restore policy on every OS, over the
# Wayland backend (wayland-client only) on Linux or the Win32 one.
subdir('src/display')
# Real port adapters (filesystem, clock, folders, log sink, HTTP, Artwork,
# ...), per OS where they differ.
subdir('src/platform')
# The Platform Loop and Renderer (SDL3, GL, HarfBuzz; Wayland on Linux),
# with per-OS parts chosen in src/ui/meson.build.
subdir('src/ui')
# The `bigscreen` binary.
subdir('src/cli')

subdir('tests')
# With -Dfuzz=true the fuzz targets are built; without, their sources are
# still compiled (not linked), so a change to a parser's interface breaks
# this build rather than tools/fuzz.sh's (ticket 220).
subdir('tests/fuzz')
