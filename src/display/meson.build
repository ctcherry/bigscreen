# The Display Mode Switcher's Wayland side (display.h, marker.h): links
# only libwayland-client and osfile (plain libc), so the supervisor
# (ticket 11) can link it before SDL, GL or libmpv load. No core headers.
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
  files('display.c', 'marker.c') + display_protocol_sources + display_protocol_headers,
  include_directories: src_inc,
  dependencies: [wayland_client_dep, osfile_dep],
)

display_dep = declare_dependency(
  link_with: bigscreen_display,
  include_directories: src_inc,
  dependencies: [wayland_client_dep, osfile_dep],
)
