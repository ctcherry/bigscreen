# The Platform Loop and the Renderer: everything that needs SDL, GL,
# HarfBuzz/FreeType or Wayland. Core tests never link it.

# Pure layout and tween math, with no SDL or GL, so tests/ui/ can link it
# on its own.
bigscreen_ui_math = static_library('bigscreen_ui_math',
  files('backdrop.c', 'grid_layout.c', 'tween.c'),
  include_directories: src_inc,
  dependencies: m_dep,
)

ui_math_dep = declare_dependency(
  link_with: bigscreen_ui_math,
  include_directories: src_inc,
  dependencies: m_dep,
)

ui_deps = [core_dep, ui_math_dep, sdl3_dep, epoxy_dep, harfbuzz_dep, freetype_dep, wayland_client_dep, png_dep,
           http_curl_dep, artwork_dep, threads_dep, mpv_dep, display_port_dep]

bigscreen_ui = static_library('bigscreen_ui',
  files(
    'backdrop_draw.c',
    'cards.c',
    'gfx.c',
    'info_area.c',
    'keys.c',
    'keys_viewer.c',
    'loop.c',
    'pacer.c',
    'playback_hold.c',
    'playback_overlay.c',
    'player_mpv.c',
    'rail.c',
    'renderer.c',
    'screenshot.c',
    'toast.c',
    'text.c',
    'textures.c',
    'workers.c',
    'screens/error_page.c',
    'screens/exit_confirm.c',
    'screens/menu.c',
    'screens/movie_page.c',
    'screens/movies_grid.c',
    'screens/playback.c',
    'screens/search.c',
    'screens/series_page.c',
    'screens/track_picker.c',
    'screens/notices_page.c',
    'screens/placeholders.c',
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
