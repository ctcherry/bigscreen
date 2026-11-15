# Real port adapters. Adapters with heavy dependencies (libcurl HTTP,
# libmpv Player, Wayland Display Mode Switcher, SDL loop and renderer) go in
# their own static libraries here so core tests never link them.
#
# The light ones: the fs and clock ports (per OS, ADR 0012), with the fs
# port's probe threads (fs_probe.c, pthreads on every OS).
platform_deps = [core_dep, osfile_dep, threads_dep]

# Per OS: the fs and clock ports, the folder lookup (folders_*.c), where
# shipped data sits next to the binary (data_root_*.c), where `paths`
# looks for the Media Share (share_roots_*.c) and this boot's id for the
# refresh-switch count (refresh_count_*.c, ticket 261; none on Windows).
if host_system == 'windows'
  # The fs port's stat reads the file's DACL (dacl_win32.c) for
  # others_can_read.
  platform_os_sources = files('clock_win32.c', 'dacl_win32.c', 'data_root_win32.c', 'environ_win32.c',
                               'folders_win32.c', 'fs_win32.c', 'share_roots_win32.c', 'refresh_count_win32.c')
  platform_os_args = []
  # SHGetKnownFolderPath, CoTaskMemFree, GetUserNameExW; WNetOpenEnumW,
  # NetShareEnum and getnameinfo.
  platform_deps += [cc.find_library('shell32'), cc.find_library('ole32'), cc.find_library('secur32'),
                    cc.find_library('mpr'), cc.find_library('netapi32'), cc.find_library('ws2_32')]
else
  platform_os_sources = files('clock_posix.c', 'data_root_linux.c', 'environ_posix.c', 'folders_linux.c',
                               'fs_posix.c', 'share_roots_linux.c', 'refresh_count_linux.c')
  platform_os_args = ['-DBS_DATADIR="' + bs_data_dir + '"']
endif

bigscreen_platform = static_library('bigscreen_platform',
  platform_os_sources + files('fs_probe.c', 'log_sink.c', 'refresh_count.c', 'switches.c'),
  include_directories: src_inc,
  c_args: platform_os_args,
  dependencies: platform_deps,
)

platform_dep = declare_dependency(
  link_with: bigscreen_platform,
  include_directories: src_inc,
  dependencies: platform_deps,
)

# The network thread's per-host FIFO (net_queue.c): a pure rule with no
# libcurl or threads, so tests/platform/ links it on its own.
bigscreen_net_queue = static_library('bigscreen_net_queue',
  files('net_queue.c'),
  include_directories: src_inc,
  dependencies: [core_dep],
)

net_queue_dep = declare_dependency(
  link_with: bigscreen_net_queue,
  include_directories: src_inc,
  dependencies: [core_dep],
)

# The Catalog Source HTTP port over libcurl, kept apart so core tests never
# link libcurl.
# The socket error's words are per OS (net_os_*.c): errno or Winsock.
net_os_source = files(host_system == 'windows' ? 'net_os_win32.c' : 'net_os_posix.c')

bigscreen_http_curl = static_library('bigscreen_http_curl',
  files('http_curl.c', 'net_curl.c') + net_os_source,
  include_directories: src_inc,
  dependencies: [core_dep, net_queue_dep, curl_dep, threads_dep],
)

http_curl_dep = declare_dependency(
  link_with: bigscreen_http_curl,
  include_directories: src_inc,
  dependencies: [core_dep, net_queue_dep, curl_dep, threads_dep],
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

# Art I/O timing (ticket 37): the per-stage records and their pure
# summing up, linked by the Artwork port and the renderer's loaders, and
# by tests/platform/ on its own.
bigscreen_art_io = static_library('bigscreen_art_io',
  files('art_io.c'),
  include_directories: src_inc,
  dependencies: [core_dep, osfile_dep],
)

art_io_dep = declare_dependency(
  link_with: bigscreen_art_io,
  include_directories: src_inc,
  dependencies: [core_dep, osfile_dep],
)

# The real Artwork port: workers, codecs (libjpeg, libwebp, libpng), title
# cards (FreeType), downloads on the network thread. Linked by the binary
# and by the renderer (whose texture loader decodes the cached variants).
# The art store (ticket 37b) is here too: the seam (art_store.c), the
# files and the trial's one-file backends (SQLite and the pack).
artwork_deps = [core_dep, platform_dep, http_curl_dep, art_image_dep, art_io_dep, jpeg_dep, webp_dep, png_dep,
                freetype_dep, threads_dep, osfile_dep, sqlite_dep]

bigscreen_artwork = static_library('bigscreen_artwork',
  files('art_codec.c', 'art_store.c', 'art_store_files.c', 'art_store_pack.c', 'art_store_sqlite.c', 'art_titlecard.c', 'artwork.c'),
  include_directories: src_inc,
  dependencies: artwork_deps,
)

artwork_dep = declare_dependency(
  link_with: bigscreen_artwork,
  include_directories: src_inc,
  dependencies: artwork_deps,
)

# Single instance, raise and closing (instance.h): the shared policy over
# the per-OS primitives (instance_os.h; ADR 0011, ADR 0012). On Linux libc,
# threads, osfile and the core's libc-only folder rule (core_paths_dep)
# only, so main() runs it before SDL, GL or libmpv; linked by
# the binary, the loop and the watcher. On Windows a named mutex and a
# window message (instance_os_win32.c), keyed by the data folder from the
# folder lookup.
if host_system == 'windows'
  instance_os_sources = files('instance_os_win32.c')
  instance_deps = [threads_dep, osfile_dep, platform_dep, cc.find_library('comctl32'),
                   cc.find_library('advapi32')]
else
  instance_os_sources = files('instance_os_posix.c')
  instance_deps = [threads_dep, osfile_dep, core_paths_dep]
endif

bigscreen_instance = static_library('bigscreen_instance',
  files('instance.c') + instance_os_sources,
  include_directories: src_inc,
  dependencies: instance_deps,
)

instance_dep = declare_dependency(
  link_with: bigscreen_instance,
  include_directories: src_inc,
  dependencies: instance_deps,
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
  dependencies: [core_dep, platform_dep, display_shared_dep, threads_dep, m_dep],
)

display_port_dep = declare_dependency(
  link_with: bigscreen_display_port,
  include_directories: src_inc,
  dependencies: [core_dep, platform_dep, display_dep, threads_dep, m_dep],
)
