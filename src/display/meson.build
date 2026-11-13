# The Display library: plain C, no core headers, so the Supervisor
# (cli/watcher.h) can link it before SDL, GL or libmpv load.
#
# The shared part, for every OS (ADR 0011, ADR 0012): the marker (written
# through osfile), the answer queue and the next-start backstop, over the
# backend primitives in display_os.h. It names no implementation, so tests
# link it with a fake.
#
# mode_pick.c is the one rule both backends pick a mode for a rate by.
# mode_rules.c is the Win32 backend's pure part (exact rates, the mode
# list, which devices are skipped), and presence.c its Displays gone and
# back by name (ticket 18), built everywhere so their tests run on every OS.
bigscreen_display_shared = static_library('bigscreen_display_shared',
  files('answers.c', 'backstop.c', 'marker.c', 'mode_pick.c', 'mode_rules.c', 'presence.c'),
  include_directories: src_inc,
  dependencies: [osfile_dep],
)

display_shared_dep = declare_dependency(
  link_with: bigscreen_display_shared,
  include_directories: src_inc,
  dependencies: [osfile_dep],
)

if host_system == 'windows'
  # The Win32 backend (display_win32.h, display_os_win32.c):
  # ChangeDisplaySettingsExW to switch, QueryDisplayConfig (read-only) for
  # names and exact rates. user32 only.
  display_os_deps = [display_shared_dep, cc.find_library('user32')]
  bigscreen_display = static_library('bigscreen_display',
    files('display_win32.c', 'display_os_win32.c'),
    include_directories: src_inc,
    dependencies: display_os_deps,
  )

  display_dep = declare_dependency(
    link_with: bigscreen_display,
    include_directories: src_inc,
    dependencies: display_os_deps,
  )
  subdir_done()
endif

# The Linux backend: Wayland (display.h, display_os_linux.c), linking only
# libwayland-client.
wayland_scanner = find_program(
  dependency('wayland-scanner', native: true).get_variable(pkgconfig: 'wayland_scanner'),
  native: true,
)

display_protocol_sources = []
display_protocol_headers = []
foreach proto : ['kde-output-device-v2', 'kde-output-management-v2', 'wlr-output-management-unstable-v1']
  xml = meson.project_source_root() / 'protocols' / proto + '.xml'
  display_protocol_headers += custom_target(proto + '-client-header',
    input: xml,
    output: proto + '-client-protocol.h',
    command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
  )
  display_protocol_sources += custom_target(proto + '-code',
    input: xml,
    output: proto + '-protocol.c',
    command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
  )
endforeach

bigscreen_display = static_library('bigscreen_display',
  files('display.c', 'display_os_linux.c') + display_protocol_sources + display_protocol_headers,
  include_directories: src_inc,
  dependencies: [display_shared_dep, wayland_client_dep, threads_dep],
)

# The shared part with this OS's backend.
display_dep = declare_dependency(
  link_with: bigscreen_display,
  include_directories: src_inc,
  dependencies: [display_shared_dep, wayland_client_dep, threads_dep],
)
