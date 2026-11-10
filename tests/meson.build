# Two seams (spec, Testing Decisions):
#   tests/core/  in-process: the headless core over six faked ports, real
#                catalog.db/state.db on temp dirs. One executable per area.
#   tests/cli/   the real `bigscreen` binary as a subprocess.
#   tests/ui/    pure renderer math (layout, tweens); no display needed.
# To add a test file, add its name to the matching list below.

# The harness's OS calls (temp tree, modes, the real fs the fake wraps) are
# per OS. On Windows the real fs is a stand-in in harness_os_win32.c until
# ticket 05 adds src/platform/fs_win32.c, so core tests link only the core.
if host_system == 'windows'
  test_support_core_sources = files('core/harness_os_win32.c')
  test_support_core_dep = core_dep
else
  test_support_core_sources = files('core/harness_os_posix.c')
  test_support_core_dep = platform_dep
endif

test_support_core = static_library('test_support_core',
  files('core/fakes.c', 'core/harness.c') + test_support_core_sources,
  include_directories: src_inc,
  dependencies: test_support_core_dep,
)

core_tests = [
  'test_actions',
  'test_artwork',
  'test_autoplay',
  'test_background_sync',
  'test_catalog_sync',
  'test_config',
  'test_core_harness',
  'test_error_page',
  'test_failures',
  'test_display_switch',
  'test_grid_sort_filter',
  'test_input_mapper',
  'test_pad_mouse',
  'test_movie_page',
  'test_movies_grid',
  'test_notices',
  'test_path_map',
  'test_path_style',
  'test_playback',
  'test_home',
  'test_follow_marks',
  'test_playback_overlay',
  'test_rail',
  'test_search',
  'test_series_page',
  'test_series_sync',
  'test_source_checks',
  'test_track_rules',
  'test_tracks',
  'test_util',
]

foreach name : core_tests
  exe = executable(name, files('core/' + name + '.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep],
  )
  test(name, exe, suite: 'core')
endforeach

if host_system == 'windows'
  # Only the core tests run on Windows so far: the CLI tests come with the
  # Windows CLI (ticket 08), tests/ui/ with src/ui/ (ticket 15), and the
  # Artwork tests in tests/platform/ with the platform adapters (ticket 08).
  # test_display covers the Wayland library and stays Linux-only.
  subdir_done()
endif

test_support_cli = static_library('test_support_cli',
  files('cli/cli_harness.c'),
  include_directories: src_inc,
  dependencies: core_dep,
)

cli_tests = [
  'test_cli_first_launch',
  'test_cli_check',
  'test_cli_logging',
  'test_cli_check_sources',
  'test_cli_check_files',
  'test_cli_paths',
  'test_cli_launch',
  'test_cli_supervisor',
]

# The real Supervisor around a fake app, for test_cli_supervisor.
fake_supervised_app = executable('fake_supervised_app', files('cli/fake_supervised_app.c'),
  include_directories: src_inc,
  dependencies: [supervisor_dep, raise_dep],
)

python3 = find_program('python3')
fake_source_py = meson.current_source_dir() / 'cli' / 'fake_source.py'

foreach name : cli_tests
  exe = executable(name, files('cli/' + name + '.c'),
    include_directories: src_inc,
    link_with: test_support_cli,
    dependencies: core_dep,
  )
  test(name, exe,
    suite: 'cli',
    depends: [bigscreen_exe, fake_supervised_app],
    env: {
      'BIGSCREEN_BIN': bigscreen_exe.full_path(),
      'FAKE_APP_BIN': fake_supervised_app.full_path(),
      'PYTHON3': python3.full_path(),
      'FAKE_SOURCE_PY': fake_source_py,
      'FIXTURE_ART_DIR': meson.current_source_dir() / 'fixtures' / 'radarr' / 'art',
    },
  )
endforeach

# tests/ui/: the renderer's pure layout and tween math (no SDL, GL or
# display). The drawing itself is checked by screenshot
# (BIGSCREEN_SCREENSHOT), not here.
ui_tests = [
  'test_ui_math',
]

foreach name : ui_tests
  exe = executable(name, files('ui/' + name + '.c'),
    include_directories: src_inc,
    dependencies: ui_math_dep,
  )
  test(name, exe, suite: 'ui')
endforeach

# tests/platform/: the Artwork Pipeline's pure pixel work (resize, crop,
# blur, the baked backdrop); no codecs, files, threads or GL.
platform_tests = [
  'test_art_image',
]

foreach name : platform_tests
  exe = executable(name, files('platform/' + name + '.c'),
    include_directories: src_inc,
    dependencies: art_image_dep,
  )
  test(name, exe, suite: 'platform')
endforeach

# tests/platform/: the real Artwork port's queue (ticket 29), with its own
# download function in place of the network thread; no network or codecs
# (every download answers 404).
test('test_artwork_queue',
  executable('test_artwork_queue', files('platform/test_artwork_queue.c'),
    include_directories: src_inc,
    dependencies: artwork_dep,
  ),
  suite: 'platform',
)

# tests/platform/: the display library's marker and mode picking
# (src/display/); no compositor needed.
test('test_display',
  executable('test_display', files('platform/test_display.c'),
    include_directories: src_inc,
    dependencies: display_dep,
  ),
  suite: 'platform',
)
