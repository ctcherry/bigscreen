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

# The Display port over the Wayland library (src/display/): its own
# wl_display connection, a watcher thread, and the marker. Linked by the
# binary and the loop's workers; core tests use the fake instead.
bigscreen_display_port = static_library('bigscreen_display_port',
  files('display_port.c'),
  include_directories: src_inc,
  dependencies: [core_dep, display_dep, threads_dep, m_dep],
)

display_port_dep = declare_dependency(
  link_with: bigscreen_display_port,
  include_directories: src_inc,
  dependencies: [core_dep, display_dep, threads_dep, m_dep],
)

# Single instance, raise and closing (instance.h): the shared policy over
# the per-OS primitives (instance_os.h; ADR 0011, ADR 0012). libc and
# threads only, so main() runs it before SDL, GL or libmpv; linked by the
# binary, the loop and the watcher. instance_os_win32.c comes with the
# Windows instance ticket.
bigscreen_instance = static_library('bigscreen_instance',
  files('instance.c', 'instance_os_posix.c'),
  include_directories: src_inc,
  dependencies: threads_dep,
)

instance_dep = declare_dependency(
  link_with: bigscreen_instance,
  include_directories: src_inc,
  dependencies: threads_dep,
)
