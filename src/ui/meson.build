# The Platform Loop and the Renderer: everything that needs SDL, GL,
# HarfBuzz/FreeType or Wayland. Core tests never link it.

# Pure layout and tween math, with no SDL or GL, so tests/ui/ can link it
# on its own.
bigscreen_ui_math = static_library('bigscreen_ui_math',
  files('backdrop.c', 'grid_layout.c', 'hit.c', 'tween.c'),
  include_directories: src_inc,
  dependencies: m_dep,
)

ui_math_dep = declare_dependency(
  link_with: bigscreen_ui_math,
  include_directories: src_inc,
  dependencies: m_dep,
)

# The `keys` window (keys_viewer.c) and what it draws with: the batch
# drawer, text and screenshots, plus SDL's key names (keys.c), which
# [keys] validation also asks. SDL, GL and HarfBuzz/FreeType, but none of
# the Platform Loop, so it builds on every OS.
ui_keys_deps = [core_dep, ui_math_dep, sdl3_dep, epoxy_dep, harfbuzz_dep, freetype_dep, png_dep, platform_dep,
                osfile_dep, m_dep]

bigscreen_ui_keys = static_library('bigscreen_ui_keys',
  files('gfx.c', 'keys.c', 'keys_viewer.c', 'screenshot.c', 'text.c'),
  include_directories: src_inc,
  dependencies: ui_keys_deps,
)

ui_keys_dep = declare_dependency(
  link_with: bigscreen_ui_keys,
  include_directories: src_inc,
  dependencies: ui_keys_deps,
)

if host_system == 'windows'
  # Only the `keys` window so far: the Platform Loop, the Renderer and the
  # Player come to Windows with ticket 15.
  subdir_done()
endif

ui_deps = [core_dep, ui_math_dep, ui_keys_dep, sdl3_dep, epoxy_dep, harfbuzz_dep, freetype_dep, wayland_client_dep,
           png_dep, http_curl_dep, artwork_dep, threads_dep, mpv_dep, display_port_dep, instance_dep, osfile_dep]

# xdg-activation (raise.c): activating the window with a second launch's token.
ui_protocol_xml = meson.project_source_root() / 'protocols' / 'xdg-activation-v1.xml'
ui_protocol_files = [
  custom_target('xdg-activation-v1-client-header',
    input: ui_protocol_xml,
    output: 'xdg-activation-v1-client-protocol.h',
    command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
  ),
  custom_target('xdg-activation-v1-code',
    input: ui_protocol_xml,
    output: 'xdg-activation-v1-protocol.c',
    command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
  ),
]

bigscreen_ui = static_library('bigscreen_ui',
  ui_protocol_files + files(
    'raise.c',
    'backdrop_draw.c',
    'bench.c',
    'cards.c',
    'devices.c',
    'info_area.c',
    'loop.c',
    'pacer.c',
    'pad_watcher.c',
    'playback_hold.c',
    'playback_overlay.c',
    'playback_prompt.c',
    'player_mpv.c',
    'rail.c',
    'renderer.c',
    'toast.c',
    'textures.c',
    'workers.c',
    'screens/error_page.c',
    'screens/exit_confirm.c',
    'screens/home.c',
    'screens/menu.c',
    'screens/movie_page.c',
    'screens/movies_grid.c',
    'screens/playback.c',
    'screens/search.c',
    'screens/series_page.c',
    'screens/track_picker.c',
    'screens/notices_page.c',
    'screens/painters.c',
  ),
  include_directories: src_inc,
  dependencies: ui_deps,
)

ui_dep = declare_dependency(
  link_with: bigscreen_ui,
  include_directories: src_inc,
  dependencies: ui_deps,
)
