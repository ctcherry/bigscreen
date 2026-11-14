# Platform file I/O (osfile.h) and the one monotonic clock (mono.h): plain
# libc plus the OS's own calls, no core headers, so the display library, the
# Supervisor and the platform adapters can all link it. Built on every OS; the implementation is per OS
# (ADR 0012).
if host_system == 'windows'
  osfile_sources = files('osfile_win32.c', 'mono_win32.c')
  # advapi32: the private DACL for files created 0600.
  osfile_os_deps = [cc.find_library('advapi32')]
else
  osfile_sources = files('osfile_posix.c', 'mono_posix.c')
  osfile_os_deps = []
endif

bigscreen_osfile = static_library('bigscreen_osfile',
  osfile_sources + files('osfile_log.c', 'osfile_temp.c'),
  include_directories: src_inc,
  dependencies: osfile_os_deps,
)

osfile_dep = declare_dependency(
  link_with: bigscreen_osfile,
  include_directories: src_inc,
  dependencies: osfile_os_deps,
)
