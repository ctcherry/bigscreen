# The Platform Loop and the Renderer: everything that needs SDL, GL,
# HarfBuzz/FreeType or (on Linux) Wayland. Core tests never link it.

# Pure layout and tween math (the keys overlay's included) (and the dev aids' parsing, the bench's idle wakeup rules, the loop's draw, prewarm, pump or sleep, which loop section held the loop, the mpv log's repeat counter, the end-file's detail, a fresh mpv's [mpv] names and log level, which mpv event belongs to which load, when a stopped mpv counts as stuck, what is kept awake, when to update the pads, whether the session's end waits for a call into the core), with no
# SDL or GL, so tests/ui/ can link it on its own.
bigscreen_ui_math = static_library('bigscreen_ui_math',
  files('accent.c', 'atlas_alloc.c', 'backdrop.c', 'bench_rules.c', 'cold_start.c', 'core_calls.c', 'dev_aids.c', 'display_follow.c',
        'face_table.c', 'grid_layout.c', 'grid_motion.c', 'hdmi_audio.c', 'hdmi_eld.c', 'hdr_rules.c', 'help_layout.c', 'hit.c', 'home_rows.c', 'icon_shape.c', 'keep_awake.c', 'list_scroll.c', 'log_repeat.c', 'loop_rules.c', 'loop_slow.c', 'model_find.c', 'mpv_cache.c', 'mpv_files.c', 'mpv_last_error.c', 'mpv_setup.c', 'mpv_stop.c', 'pace_rules.c', 'pad_poll_rules.c', 'page_layout.c', 'prefetch_rules.c', 'program_cache_rules.c', 'rail_layout.c', 'text_wrap.c', 'texture_rules.c', 'texture_sched.c', 'title_fit.c', 'tween.c', 'visibility.c',
        'window_mode.c'),
  include_directories: src_inc,
  dependencies: [m_dep, osfile_dep], # osfile: the clock cold_start.c marks by (osfile/mono.h)
)

ui_math_dep = declare_dependency(
  link_with: bigscreen_ui_math,
  include_directories: src_inc,
  dependencies: [m_dep, osfile_dep],
)

# The `keys` window (keys_viewer.c) and what it draws with: the batch
# drawer, text and screenshots, plus SDL's key names (keys.c), which
# [keys] validation also asks. SDL, GL and HarfBuzz/FreeType, but none of
# the Platform Loop, so it builds on every OS.
ui_keys_deps = [core_dep, ui_math_dep, sdl3_dep, epoxy_dep, harfbuzz_dep, freetype_dep, png_dep, platform_dep,
                osfile_dep, m_dep]

bigscreen_ui_keys = static_library('bigscreen_ui_keys',
  files('gfx.c', 'gfx_prof.c', 'icons.c', 'keys.c', 'keys_viewer.c', 'program_cache.c', 'program_file.c', 'screenshot.c',
        'text.c'),
  include_directories: src_inc,
  dependencies: ui_keys_deps,
)

ui_keys_dep = declare_dependency(
  link_with: bigscreen_ui_keys,
  include_directories: src_inc,
  dependencies: ui_keys_deps,
)

# The Platform Loop's per-OS parts (ADR 0012). Linux: Wayland frame-callback
# pacing (pacer_linux.c), the pad watcher, xdg-activation for a second
# launch's raise, the bench's /proc readings and kscreen-doctor, the clock
# style from LC_TIME, the upload thread's surfaceless EGL context, and the
# HDMI ELDs for the playback log (hdmi_eld_linux.c, ticket 52; none on Windows)
# and the running PCM and its channel map for the HDMI audio line
# (hdmi_audio_linux.c, ticket 261; none on Windows).
# Windows: swap interval 1 and DwmFlush, no pad watcher (open pads are polled), the raise
# message's window subclass, the bench's GetProcessTimes, per-thread
# context switches and SC_MONITORPOWER, the clock style from the Region
# settings, the upload thread's second WGL context (made by SDL),
# the window's monitor as the Display to switch (display_target_win32.c),
# and the window minimised or the display off counting as hidden
# (window_os_win32.c; nothing on Linux), and ES_SYSTEM_REQUIRED beside
# SDL's display-required during playback and the bench (keep_awake_win32.c).
# Closing the audio device before a mode change (audio_sink.h, ticket 52c):
# libpulse on Linux when its headers are there (the Flatpak's SDK has
# them, for libmpv's ao_pulse), else audio_sink_none.c, as on Windows. Like
# libmpv it is opened on first use (dynlib.h), not linked.
if host_system == 'windows'
  ui_os_sources = files(
    'audio_sink_none.c',
    'bench_os_win32.c',
    'hdr_surface_none.c',
    'display_target_win32.c',
    'dynlib_win32.c',
    'hdmi_audio_win32.c',
    'hdmi_eld_win32.c',
    'keep_awake_win32.c',
    'locale_win32.c',
    'pacer_win32.c',
    'pad_watcher_win32.c',
    'raise_win32.c',
    'upload_context_win32.c',
    'window_os_win32.c',
  )
  ui_os_deps = [cc.find_library('dwmapi'), cc.find_library('comctl32'), cc.find_library('user32')]
else
  # xdg-activation (raise_linux.c): activating the window with a second launch's token.
  ui_protocol_xml = meson.project_source_root() / 'protocols' / 'xdg-activation-v1.xml'
  # presentation-time (pacer_linux.c): whether each frame reached the screen, for the bench.
  ui_presentation_xml = meson.project_source_root() / 'protocols' / 'presentation-time.xml'
  # color-management-v1 (hdr_surface_wayland.c): the window tagged PQ/BT.2020 for HDR output.
  ui_color_xml = meson.project_source_root() / 'protocols' / 'color-management-v1.xml'
  libpulse_dep = dependency('libpulse', required: false)
  ui_os_sources = files(
    libpulse_dep.found() ? 'audio_sink_pulse.c' : 'audio_sink_none.c',
    'bench_os_linux.c',
    'display_target_linux.c',
    'dynlib_posix.c',
    'hdmi_audio_linux.c',
    'hdmi_eld_linux.c',
    'hdr_surface_wayland.c',
    'keep_awake_linux.c',
    'locale_posix.c',
    'pacer_linux.c',
    'pad_watcher_linux.c',
    'raise_linux.c',
    'upload_context_linux.c',
    'window_os_linux.c',
  ) + [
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
    custom_target('presentation-time-client-header',
      input: ui_presentation_xml,
      output: 'presentation-time-client-protocol.h',
      command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    ),
    custom_target('presentation-time-code',
      input: ui_presentation_xml,
      output: 'presentation-time-protocol.c',
      command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    ),
    custom_target('color-management-v1-client-header',
      input: ui_color_xml,
      output: 'color-management-v1-client-protocol.h',
      command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    ),
    custom_target('color-management-v1-code',
      input: ui_color_xml,
      output: 'color-management-v1-protocol.c',
      command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    ),
  ]
  ui_os_deps = [wayland_client_dep, dependency('dl'),
                libpulse_dep.partial_dependency(compile_args: true, includes: true)]
endif

# libmpv's headers only: it is opened on the first Play (mpv_lazy.c, dynlib.h), not linked.
ui_deps = [core_dep, ui_math_dep, ui_keys_dep, sdl3_dep, epoxy_dep, harfbuzz_dep, freetype_dep, png_dep,
           http_curl_dep, artwork_dep, threads_dep, mpv_dep.partial_dependency(compile_args: true, includes: true),
           display_port_dep, instance_dep, osfile_dep] + ui_os_deps

bigscreen_ui = static_library('bigscreen_ui',
  ui_os_sources + files(
    'raise.c',
    'backdrop_draw.c',
    'bench.c',
    'bench_nvml.c',
    'bench_report.c',
    'bench_player.c',
    'cards.c',
    'devices.c',
    'info_area.c',
    'hdr_compose.c',
    'loop.c',
    'mpv_lazy.c',
    'playback_hold.c',
    'info_panel.c',
    'playback_overlay.c',
    'playback_prompt.c',
    'player_mpv.c',
    'rail.c',
    'renderer.c',
    'toast.c',
  'help_overlay.c',
    'textures.c',
    'texture_pool.c',
    'upload_loop.c',
    'upload_thread.c',
    'textures_stats.c',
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
