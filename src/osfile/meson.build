# Platform file I/O (osfile.h): plain libc plus the OS's own calls, no core
# headers, so the display library, the supervisor and the platform adapters
# can all link it. Built on every OS; the implementation is per OS
# (ADR 0012).
if host_system == 'windows'
  osfile_sources = files('osfile_win32.c')
else
  osfile_sources = files('osfile_posix.c')
endif

bigscreen_osfile = static_library('bigscreen_osfile',
  osfile_sources,
  include_directories: src_inc,
)

osfile_dep = declare_dependency(
  link_with: bigscreen_osfile,
  include_directories: src_inc,
)
