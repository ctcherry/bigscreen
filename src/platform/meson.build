# POSIX-only adapters. Adapters with heavy dependencies (libcurl HTTP,
# libmpv Player, Wayland Display Mode Switcher, SDL loop and renderer) go in
# their own static libraries here so core tests never link them.
bigscreen_platform = static_library('bigscreen_platform',
  files('clock_posix.c', 'fs_posix.c', 'log_sink.c'),
  include_directories: src_inc,
  dependencies: [core_dep, threads_dep],
)

platform_dep = declare_dependency(
  link_with: bigscreen_platform,
  include_directories: src_inc,
  dependencies: [core_dep, threads_dep],
)

# The Catalog Source HTTP port over libcurl, kept apart so core tests never
# link libcurl.
bigscreen_http_curl = static_library('bigscreen_http_curl',
  files('http_curl.c', 'net_curl.c'),
  include_directories: src_inc,
  dependencies: [core_dep, curl_dep, threads_dep],
)

http_curl_dep = declare_dependency(
  link_with: bigscreen_http_curl,
  include_directories: src_inc,
  dependencies: [core_dep, curl_dep, threads_dep],
)

# The Artwork Pipeline's pure pixel work (resize, crop, blur, the baked
# backdrop), with no codecs, files or threads, so tests/platform/ links it
# on its own.
bigscreen_art_image = static_library('bigscreen_art_image',
  files('art_image.c'),
  include_directories: src_inc,
  dependencies: [core_dep, m_dep],
)

art_image_dep = declare_dependency(
  link_with: bigscreen_art_image,
  include_directories: src_inc,
  dependencies: [core_dep, m_dep],
)

# The real Artwork port: workers, codecs (libjpeg, libwebp, libpng), title
# cards (FreeType), downloads on the network thread. Linked by the binary
# and by the renderer (whose texture loader decodes the cached variants).
artwork_deps = [core_dep, platform_dep, http_curl_dep, art_image_dep, jpeg_dep, webp_dep, png_dep,
                freetype_dep, threads_dep]

bigscreen_artwork = static_library('bigscreen_artwork',
  files('art_codec.c', 'art_titlecard.c', 'artwork.c'),
  include_directories: src_inc,
  dependencies: artwork_deps,
)

artwork_dep = declare_dependency(
  link_with: bigscreen_artwork,
  include_directories: src_inc,
  dependencies: artwork_deps,
)

# The Display port: the shared restore policy (the marker rules, the
# backstop, Settle, the answer queue) over the Display backend
# (src/display/display_os.h). Built against the shared part only, so
# tests/platform/ can link it with a fake backend; the binary and the
# loop's workers get this OS's backend through display_port_dep. Core
# tests use the core's fake port instead.
bigscreen_display_port = static_library('bigscreen_display_port',
  files('display_port.c'),
  include_directories: src_inc,
  dependencies: [core_dep, display_shared_dep, m_dep],
)

display_port_dep = declare_dependency(
  link_with: bigscreen_display_port,
  include_directories: src_inc,
  dependencies: [core_dep, display_dep, threads_dep, m_dep],
)

# The app's side of single instance (ticket 11): accepts "raise" requests
# on the Supervisor's socket. Plain POSIX; linked by the binary and the loop.
bigscreen_raise = static_library('bigscreen_raise',
  files('raise_listener.c'),
  include_directories: src_inc,
  dependencies: threads_dep,
)

raise_dep = declare_dependency(
  link_with: bigscreen_raise,
  include_directories: src_inc,
  dependencies: threads_dep,
)
