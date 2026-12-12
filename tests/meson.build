# Two seams (spec, Testing Decisions):
#   tests/core/  in-process: the headless core over six faked ports, real
#                catalog.db/state.db on temp dirs. One executable per area.
#   tests/cli/   the real `bigscreen` binary as a subprocess.
#   tests/ui/    pure renderer math (layout, tweens); no display needed. Where
#                EGL is found, also test_render_gl: the rendering files on an
#                offscreen GL context (see its block at the end).
# To add a test file, add its name to the matching list below.

# The harness's OS calls (temp tree, modes, the real fs the fake wraps) are
# per OS. The real fs is fs_posix or fs_win32, from platform_dep.
if host_system == 'windows'
  test_support_core_sources = files('core/harness_os_win32.c')
else
  test_support_core_sources = files('core/harness_os_posix.c')
endif
test_support_core_dep = platform_dep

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
  'test_check_steps',
  'test_config',
  'test_core_harness',
  'test_error_page',
  'test_failures',
  'test_fs_errors',
  'test_display_switch',
  'test_display_loss',
  'test_grid_sort_filter',
  'test_help',
  'test_info_rules',
  'test_input_mapper',
  'test_media_facts',
  'test_pad_mouse',
  'test_edge_scroll',
  'test_movie_page',
  'test_movies_grid',
  'test_notices',
  'test_path_map',
  'test_path_style',
  'test_path_suggest',
  'test_paths',
  'test_playback',
  'test_home',
  'test_home_rules',
  'test_follow_marks',
  'test_playback_overlay',
  'test_rail',
  'test_sample_files',
  'test_screen_focus',
  'test_search',
  'test_stale_screens',
  'test_series_page',
  'test_series_sync',
  'test_source_checks',
  'test_source_parse',
  'test_store',
  'test_track_defaults',
  'test_track_rules',
  'test_tracks',
  'test_util',
]
# The harness's own temp tree under a non-ASCII TEMP (Windows only).
if host_system == 'windows'
  core_tests += ['test_core_harness_win32']
endif

# Core tests that do much more work than the rest get longer than meson's
# 30 s: under the sanitizers on a busy box (Wine beside them in check.sh)
# test_home_rules has hit it, while taking about 6 s on its own (the
# standalone test_bench_home and test_focus_settles below get the same).
core_test_timeouts = {'test_home_rules': 120}
foreach name : core_tests
  exe = executable(name, files('core/' + name + '.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep],
  )
  test(name, exe, suite: 'core', timeout: core_test_timeouts.get(name, 30))
endforeach

# Ticket 168: after the frame-callback wait, a held key's repeat waits for
# the next pass while a first press reaches the frame: the core driven
# with loop_rules (src/ui/loop_rules.c, pure) as loop.c calls it.
test('test_post_wait',
  executable('test_post_wait', files('core/test_post_wait.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep, ui_math_dep],
  ),
  suite: 'core',
)

# Ticket 63: the core's focus moves through the Movies grid's motion
# (src/ui/grid_motion.c, pure): at rest the ring sits exactly on a card.
test('test_bench_home',
  executable('test_bench_home', files('core/test_bench_home.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep, ui_math_dep],
  ),
  suite: 'core',
  timeout: 120,
)
# Ticket 163: the bench's movies-grid moves stay within next20's rows.
test('test_bench_grid',
  executable('test_bench_grid', files('core/test_bench_grid.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep, ui_math_dep],
  ),
  suite: 'core',
)
# Ticket 250: the bench library (tools/bench-fixture.sh) through the real
# core: a Home row home-scroll can scroll, and a grid as long as
# winbox's. Its Movies come from serve_sources.py --dump-movies with
# the script's settings, dated back from the fake Clock's wall time
# (harness's 1794182400000 ms), so only where python3 runs the build
# (not under Wine: the JSON's path is the build machine's).
bench_fixture_python = find_program('python3', required: false)
if bench_fixture_python.found() and host_system != 'windows'
  bench_movies_json = custom_target('bench_movies_json',
    output: 'bench_movies.json',
    input: files('fixtures/serve_sources.py'),
    command: [bench_fixture_python, '-B', '@INPUT@', '--dump-movies', '--copies', '11', '--recent', '13',
              '--now', '1794182400'],
    capture: true,
  )
  test('test_bench_fixture',
    executable('test_bench_fixture', files('core/test_bench_fixture.c'),
      include_directories: src_inc,
      link_with: test_support_core,
      dependencies: [test_support_core_dep, sqlite_dep, ui_math_dep],
    ),
    args: [bench_movies_json],
    suite: 'core',
  )
endif
# Ticket 166: not presenting, driven also through the loop's rule
# (src/ui/loop_rules.c, pure) as loop.c calls the core.
test('test_not_presenting',
  executable('test_not_presenting', files('core/test_not_presenting.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep, ui_math_dep],
  ),
  suite: 'core',
)
test('test_focus_settles',
  executable('test_focus_settles', files('core/test_focus_settles.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep, ui_math_dep],
  ),
  suite: 'core',
  timeout: 120,
)

# tests/platform/: platform file I/O (src/osfile/), on every OS: atomic
# replace over an existing file, non-inheritable handles, create-new,
# append. Its few OS calls are per OS, like the core harness's.
if host_system == 'windows'
  osfile_test_os = files('platform/osfile_test_os_win32.c')
else
  osfile_test_os = files('platform/osfile_test_os_posix.c')
endif

# A saved GL program's file (src/ui/program_file.c): no GL, on every OS.
test('test_program_file',
  executable('test_program_file', files('ui/test_program_file.c', '../src/ui/program_file.c') + osfile_test_os,
    include_directories: src_inc,
    dependencies: [core_dep, osfile_dep],
  ),
  suite: 'ui',
)

# The environment switches (src/platform/switches.c): the reading rule,
# the table and the start-up line, on every OS.
test('test_switches',
  executable('test_switches', files('platform/test_switches.c'),
    include_directories: src_inc,
    dependencies: platform_dep,
  ),
  suite: 'platform',
)

# The single-instance policy (src/platform/instance.c) over a fake OS layer
# in the test, on every OS.
test('test_instance',
  executable('test_instance', files('platform/test_instance.c', '../src/platform/instance.c'),
    include_directories: src_inc,
    dependencies: [core_dep, osfile_dep],
  ),
  suite: 'platform',
)

test('test_osfile',
  executable('test_osfile', files('platform/test_osfile.c') + osfile_test_os,
    include_directories: src_inc,
    dependencies: osfile_dep,
  ),
  suite: 'platform',
)

# tests/platform/: the refresh-switch count since boot (refresh_count.c,
# ticket 261), with the boot id passed in, so on every OS.
test('test_refresh_count',
  executable('test_refresh_count', files('platform/test_refresh_count.c') + osfile_test_os,
    include_directories: src_inc,
    dependencies: platform_dep,
  ),
  suite: 'platform',
)

# tests/platform/: the one monotonic clock (osfile/mono.h, XC-14) that the
# Clock port and the loop both read, on every OS.
test('test_mono_clock',
  executable('test_mono_clock', files('platform/test_mono_clock.c'),
    include_directories: src_inc,
    dependencies: [platform_dep, osfile_dep],
  ),
  suite: 'platform',
)

if host_system != 'windows'
  # tests/platform/: the POSIX fs and clock ports (test_fs_win32's
  # counterpart); it defines readdir itself to give DT_UNKNOWN and a
  # failing listing (libdl for dlsym's RTLD_NEXT).
  test('test_fs_posix',
    executable('test_fs_posix', files('platform/test_fs_posix.c'),
      include_directories: src_inc,
      dependencies: [platform_dep, cc.find_library('dl', required: false)],
    ),
    suite: 'platform',
  )

  # tests/platform/: the POSIX fs port's asynchronous start check
  # (fs_probe.c): answered from a thread with the share's state.
  test('test_fs_probe',
    executable('test_fs_probe', files('platform/test_fs_probe.c', 'platform/osfile_test_os_posix.c'),
      include_directories: src_inc,
      dependencies: platform_dep,
    ),
    suite: 'platform',
  )
endif

if host_system == 'windows'
  # tests/platform/: the Win32 fs and clock ports and their edge (UTF-16
  # paths, Win32 errors), on a real disk under Wine or on the PC.
  test('test_fs_win32',
    executable('test_fs_win32', files('platform/test_fs_win32.c', 'platform/osfile_test_os_win32.c'),
      include_directories: src_inc,
      dependencies: platform_dep,
    ),
    suite: 'platform',
  )

  # tests/platform/: the data root next to the binary (the exe's folder)
  # and the folder lookup (environment first, then the known folders).
  test('test_host_win32',
    executable('test_host_win32', files('platform/test_host_win32.c'),
      include_directories: src_inc,
      dependencies: platform_dep,
    ),
    suite: 'platform',
  )

  # tests/platform/: the DACL classifier behind others_can_read, fed SDDL
  # strings, then the real files fs_win32 makes and reads.
  test('test_dacl_win32',
    executable('test_dacl_win32', files('platform/test_dacl_win32.c', 'platform/osfile_test_os_win32.c'),
      include_directories: src_inc,
      dependencies: platform_dep,
    ),
    suite: 'platform',
  )
endif

# The Media Share's folders off the loop thread (src/cli/shares_check.c,
# XC-2): a stand-in check that hangs until the test lets it go. Under
# -Db_sanitize=thread it is the race check.
test('test_shares_check',
  executable('test_shares_check', files('cli/test_shares_check.c', '../src/cli/shares_check.c'),
    include_directories: src_inc,
    dependencies: [core_dep, osfile_dep, threads_dep],
  ),
  suite: 'cli',
)

# The CLI harness: shared cli_harness.c and fake_source.c (the fake
# Sonarr/Radarr, a thread in the test) over a per-OS cli_harness_os_*.c.
cli_os = host_system == 'windows' ? 'win32' : 'posix'
cli_os_deps = host_system == 'windows' ? [cc.find_library('ws2_32'), cc.find_library('version')] : []
test_support_cli = static_library('test_support_cli',
  files('cli/cli_harness.c', 'cli/fake_source.c', 'cli/cli_harness_os_' + cli_os + '.c'),
  include_directories: src_inc,
  dependencies: [core_dep, threads_dep] + cli_os_deps,
)

cli_tests = [
  'test_cli_first_launch',
  'test_cli_check',
  'test_cli_logging',
  'test_cli_check_sources',
  'test_cli_check_files',
  'test_cli_paths',
  'test_cli_launch',
]
cli_depends = [bigscreen_exe]
# Under Wine, the Linux side's paths are seen through drive Z:, and the
# child finds SDL3.dll on the PATH Wine builds from WINEPATH. (The PC's
# test zip puts the DLLs beside the exe instead; ticket 10.)
host_drive = host_system == 'windows' ? 'Z:' : ''
cli_env = {
  'BIGSCREEN_BIN': host_drive + bigscreen_exe.full_path(),
  'FIXTURE_ART_DIR': host_drive + (meson.current_source_dir() / 'fixtures' / 'radarr' / 'art'),
}
if host_system == 'windows'
  cli_env += {'WINEPATH': host_drive + (sdl3_dep.get_variable(pkgconfig: 'prefix') / 'bin')}
endif

# chmod, file modes and geteuid: POSIX only.
if host_system != 'windows'
  cli_tests += ['test_cli_permissions_posix']
endif

# Windows always has a display: `keys` opens its window there, and
# WM_CLOSE ends it; `display-modes` lists Wine's fake monitor. Single
# instance runs the real instance layer in a fake app with an SDL window of
# bigscreen's class (fake_instance_app.c), for test_cli_instance_win32.
# bigscreen.com, the console launcher, passes output, exit codes and
# arguments through.
if host_system == 'windows'
  cli_tests += ['test_cli_display_modes_win32', 'test_cli_keys_win32', 'test_cli_instance_win32',
                'test_cli_launcher_win32', 'test_cli_lifecycle_win32', 'test_cli_manifest_win32',
                'test_cli_harness_win32']
  fake_instance_app = executable('fake_instance_app', files('cli/fake_instance_app.c'),
    include_directories: src_inc,
    dependencies: [instance_dep, sdl3_dep],
  )
  # tests/tools/: crash.exe <pid>, the hardware checklist's crash tool,
  # also used by test_cli_lifecycle_win32. Not installed: build-zip.sh puts
  # it in the test zip only.
  crash_exe = executable('crash', files('tools/crash_win32.c'))
  # split_writer.exe: bigscreen.exe's stand-in for a line whose "é" comes
  # in two writes (test_cli_launcher_win32).
  split_writer = executable('split_writer', files('cli/split_writer_win32.c'))
  # launcher_race.com: bigscreen.com built with RELAY_TEST_EVENTS, named
  # events by which a test orders the two shared relays (a turn to write,
  # the lock found held, the write) and shows the turn and the write are
  # one step (Codex R3L-4 and R4B-2, tickets 230 and 239). Never shipped.
  launcher_race = executable('launcher_race', files('../src/cli/launcher_win32.c'),
    name_suffix: 'com',
    c_args: ['-DRELAY_TEST_EVENTS'],
    link_args: ['-municode'],
    win_subsystem: 'console',
  )
  cli_depends += [fake_instance_app, bigscreen_com, crash_exe, split_writer, launcher_race]
  cli_env += {
    'LAUNCHER_RACE_BIN': host_drive + launcher_race.full_path(),
    'SPLIT_WRITER_BIN': host_drive + split_writer.full_path(),
    'FAKE_APP_BIN': host_drive + fake_instance_app.full_path(),
    'BIGSCREEN_COM': host_drive + bigscreen_com.full_path(),
    'CRASH_BIN': host_drive + crash_exe.full_path(),
    # Under Wine, meson/cross/wine-wrapper.sh keeps Wine's desktop up
    # around these tests, whose children open windows (ticket 35).
    'BIGSCREEN_WINE_DESKTOP': '1',
  }
endif

# The forking Supervisor is Linux only: the real Supervisor around a fake
# app (fake_supervised_app.c), for test_cli_supervisor. `display-modes`
# with no compositor to reach (test_cli_display_modes_linux).
if host_system == 'linux'
  cli_tests += ['test_cli_flatpak_linux', 'test_cli_supervisor', 'test_cli_display_modes_linux',
                'test_cli_harness_linux']
  # Built with check.sh's asan stage's pointer-compare, it also makes an
  # invalid pointer pair on request (test_cli_harness_linux, Codex R3U-2).
  fake_app_args = get_option('c_args').contains('-fsanitize=pointer-compare') ? ['-DBS_TEST_POINTER_COMPARE'] : []
  fake_supervised_app = executable('fake_supervised_app', files('cli/fake_supervised_app.c'),
    include_directories: src_inc,
    dependencies: [watcher_dep, instance_dep],
    c_args: fake_app_args,
  )
  cli_depends += [fake_supervised_app]
  cli_env += {'FAKE_APP_BIN': fake_supervised_app.full_path()}
endif

# The fake compositor (tests/platform/fake_compositor.c, design
# D-display-tests): a thread in the test with its own event loop, on a
# socket the test makes, speaking the three output protocols display.c
# speaks, so the display library, its backend, the Supervisor's restore
# and the real binary's start-up backstop run against a compositor in the
# suite. It links display_dep for the interface symbols and generates only
# the server headers. Without wayland-server the tests that need it build
# from tests/platform/skip_no_fake_compositor.c and exit 77 (skipped).
cli_extra_deps = {}
fake_compositor_found = false
if host_system == 'linux'
  wayland_server_dep = dependency('wayland-server', required: false)
  fake_compositor_found = wayland_server_dep.found()
endif
if fake_compositor_found
  fake_compositor_headers = []
  foreach proto : ['kde-output-device-v2', 'kde-output-management-v2', 'wlr-output-management-unstable-v1']
    fake_compositor_headers += custom_target(proto + '-server-header',
      input: meson.project_source_root() / 'protocols' / proto + '.xml',
      output: proto + '-server-protocol.h',
      command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
    )
  endforeach
  test_support_wayland = static_library('test_support_wayland',
    files('platform/fake_compositor.c') + fake_compositor_headers,
    include_directories: src_inc,
    dependencies: [wayland_server_dep, threads_dep],
  )
  fake_compositor_dep = declare_dependency(
    link_with: test_support_wayland,
    include_directories: include_directories('platform'),
    dependencies: [display_dep, wayland_server_dep, threads_dep],
    compile_args: ['-DBS_HAVE_FAKE_COMPOSITOR'],
  )
  # The real bigscreen against it (display-modes, the start-up backstop).
  cli_tests += ['test_cli_display_linux']
  cli_extra_deps += {'test_cli_supervisor': [fake_compositor_dep], 'test_cli_display_linux': [fake_compositor_dep]}
elif host_system == 'linux'
  test('test_cli_display_linux',
    executable('test_cli_display_linux', files('platform/skip_no_fake_compositor.c')),
    suite: 'cli',
  )
endif

# The CLI tests see what bigscreen was built with (test_cli_logging: the
# version, commit and build type it logs and prints with --version). A
# stamp is expected only when meson/build-commit.sh has one to give: a git
# checkout rooted here, or a .bigscreen-commit; a tarball builds as "unknown".
fs = import('fs')
stamp_expected = fs.exists(meson.project_source_root() / '.git') or \
                 fs.exists(meson.project_source_root() / '.bigscreen-commit')
# test_cli_supervisor waits out the Supervisor's 10 s deadline once (PX-4).
cli_test_timeouts = {'test_cli_supervisor': 60}
foreach name : cli_tests
  exe = executable(name, [files('cli/' + name + '.c'), build_info_h],
    include_directories: src_inc,
    link_with: test_support_cli,
    dependencies: [core_dep] + cli_extra_deps.get(name, []),
    c_args: ['-DBS_VERSION="' + meson.project_version() + '"', build_type_arg,
             '-DBS_BUILD_STAMP_EXPECTED=' + (stamp_expected ? '1' : '0')],
  )
  test(name, exe,
    suite: 'cli',
    depends: cli_depends,
    env: cli_env,
    timeout: cli_test_timeouts.get(name, 30),
  )
endforeach

# libmpv opened on first use (src/ui/mpv_lazy.c, dynlib.h): the shim
# against the real library, which nothing links. Under Wine it is found on
# the PATH Wine builds from WINEPATH, as the exe finds it.
mpv_lazy_os = host_system == 'windows' ? files('../src/ui/dynlib_win32.c') : files('../src/ui/dynlib_posix.c')
test_mpv_lazy = executable('test_mpv_lazy', files('ui/test_mpv_lazy.c', '../src/ui/mpv_lazy.c') + mpv_lazy_os,
  include_directories: src_inc,
  dependencies: [core_dep, osfile_dep, threads_dep, mpv_dep.partial_dependency(compile_args: true, includes: true)] +
                (host_system == 'windows' ? [] : [dependency('dl')]),
)
# The same test in preload mode, a process of its own (the library opens
# once per process); a compile-time switch, not an argument, so the Windows
# test zip can run it (packaging/windows/test-manifest.py: no arguments).
test_mpv_lazy_preload = executable('test_mpv_lazy_preload', files('ui/test_mpv_lazy.c', '../src/ui/mpv_lazy.c') + mpv_lazy_os,
  include_directories: src_inc,
  c_args: ['-DBS_TEST_MPV_LAZY_PRELOAD'],
  dependencies: [core_dep, osfile_dep, threads_dep, mpv_dep.partial_dependency(compile_args: true, includes: true)] +
                (host_system == 'windows' ? [] : [dependency('dl')]),
)
# The pad watcher thread (Linux only): pads removed while events arrive,
# pipes for evdev nodes. Under -Db_sanitize=thread it is the UL-8 race check.
if host_system == 'linux'
  test_pad_watcher = executable('test_pad_watcher',
    files('ui/test_pad_watcher.c', '../src/ui/pad_watcher_linux.c'),
    include_directories: src_inc,
    dependencies: [core_dep, threads_dep],
  )
  test('test_pad_watcher', test_pad_watcher, suite: 'ui')
endif

test('test_mpv_lazy', test_mpv_lazy, suite: 'ui',
  env: host_system == 'windows' ? {'WINEPATH': host_drive + (mpv_dep.get_variable(pkgconfig: 'prefix') / 'bin')} : {},
)
# Opened ahead of the first Play on its own thread (ticket 226).
test('test_mpv_lazy_preload', test_mpv_lazy_preload, suite: 'ui',
  env: host_system == 'windows' ? {'WINEPATH': host_drive + (mpv_dep.get_variable(pkgconfig: 'prefix') / 'bin')} : {},
)

# The libmpv Player adapter (src/ui/player_mpv.c) against a scripted fake
# mpv compiled in place of mpv_lazy.c (ui/fake_mpv.c, D-loop step 8). The
# fake also defines the four SDL functions the adapter calls, so neither
# libmpv nor SDL is loaded and no window is opened.
hdmi_eld_os = files(host_system == 'windows' ? '../src/ui/hdmi_eld_win32.c' : '../src/ui/hdmi_eld_linux.c')
hdmi_audio_os = files(host_system == 'windows' ? '../src/ui/hdmi_audio_win32.c' : '../src/ui/hdmi_audio_linux.c')
test('test_player_mpv',
  executable('test_player_mpv',
    files('ui/test_player_mpv.c', 'ui/fake_mpv.c', '../src/ui/player_mpv.c', '../src/ui/audio_sink_none.c',
          'ui/fake_hdr_surface.c') +
    hdmi_eld_os + hdmi_audio_os,
    include_directories: src_inc,
    dependencies: [core_dep, ui_math_dep, platform_dep, epoxy_dep, # platform: the switch table
                   sdl3_dep.partial_dependency(compile_args: true, includes: true),
                   mpv_dep.partial_dependency(compile_args: true, includes: true)],
  ),
  suite: 'ui',
)

# The bench's report from a fixed, made-up run (src/ui/bench_testing.h,
# ticket 93): the text and the JSON against the copies in fixtures/bench/,
# kept from before the report was split out of bench.c. It links the
# window's library but opens no window and makes no GL call. Under Wine it
# finds SDL3.dll on the PATH Wine builds from WINEPATH. The kept copies'
# folder comes in $BENCH_GOLDEN_DIR, not compiled in, so the Windows test
# zip can point it at its own fixtures/bench (ticket 31); the reports go to
# a temp folder.
bench_report_env = {'BENCH_GOLDEN_DIR': host_drive + (meson.current_source_dir() / 'fixtures' / 'bench')}
if host_system == 'windows'
  bench_report_env += {'WINEPATH': host_drive + (sdl3_dep.get_variable(pkgconfig: 'prefix') / 'bin')}
endif
test('test_bench_report',
  executable('test_bench_report', files('ui/test_bench_report.c') + osfile_test_os,
    include_directories: src_inc,
    dependencies: ui_dep,
  ),
  suite: 'ui',
  env: bench_report_env,
)

# The bench's GPU clock reader for an NVIDIA GL (tickets 251, 252), through
# the OS's code: on Windows System32's nvml.dll (none under Wine: n/a), on
# Linux libnvidia-ml.so.1 when there is an NVIDIA card. No window, no GL.
test('test_bench_gpu_clock',
  executable('test_bench_gpu_clock', files('ui/test_bench_gpu_clock.c'),
    include_directories: src_inc,
    dependencies: ui_dep,
  ),
  suite: 'ui',
  env: bench_report_env,
)

# The audio sink (src/ui/audio_sink.h, ticket 52c): libpulse opened on
# first use, against no sound server so the machine's audio is untouched;
# audio_sink_none.c on Windows and without libpulse.
if host_system == 'windows'
  audio_sink_test_src = files('../src/ui/audio_sink_none.c', '../src/ui/dynlib_win32.c')
  audio_sink_test_deps = []
else
  audio_sink_test_src = files(libpulse_dep.found() ? '../src/ui/audio_sink_pulse.c' : '../src/ui/audio_sink_none.c',
                              '../src/ui/dynlib_posix.c')
  audio_sink_test_deps = [libpulse_dep.partial_dependency(compile_args: true, includes: true), dependency('dl')]
endif
test_audio_sink = executable('test_audio_sink', files('ui/test_audio_sink.c') + audio_sink_test_src,
  include_directories: src_inc,
  dependencies: [core_dep, threads_dep] + audio_sink_test_deps,
)
# The pulse sink's state machine against a fake libpulse compiled into
# the test (no server, no thread): its caps and failure paths.
if host_system != 'windows' and libpulse_dep.found()
  test_audio_sink_pulse = executable('test_audio_sink_pulse',
    files('ui/test_audio_sink_pulse.c', '../src/ui/dynlib_posix.c'),
    include_directories: src_inc,
    dependencies: [core_dep, libpulse_dep.partial_dependency(compile_args: true, includes: true), dependency('dl')],
  )
  test('test_audio_sink_pulse', test_audio_sink_pulse, suite: 'ui')
endif
# PULSE_SERVER only where libpulse can be loaded: the Windows test zip
# ships each test's env, and the stub needs none.
test('test_audio_sink', test_audio_sink, suite: 'ui',
  env: host_system == 'windows' ? {} : {'PULSE_SERVER': 'unix:/nonexistent/bigscreen-test/native'},
)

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

# tests/platform/: the art I/O timing's summing up (ticket 37), pure.
test('test_art_io',
  executable('test_art_io', files('platform/test_art_io.c'),
    include_directories: src_inc,
    dependencies: art_io_dep,
  ),
  suite: 'platform',
)

# tests/platform/: decoding the images a Catalog Source sends (PL-6,
# PL-22): huge headers refused, truncated and corrupt files, CMYK, the
# JPEG scale step. The test makes its images with libjpeg and libwebp.
test('test_art_codec',
  executable('test_art_codec', files('platform/test_art_codec.c'),
    include_directories: src_inc,
    dependencies: [artwork_dep, jpeg_dep, webp_dep],
  ),
  suite: 'platform',
)

# tests/platform/: the real Artwork port's queue (ticket 29), with its own
# download function in place of the network thread; no network or codecs
# (every download answers 404).
test('test_artwork_queue',
  executable('test_artwork_queue', files('platform/test_artwork_queue.c') + osfile_test_os,
    include_directories: src_inc,
    dependencies: [artwork_dep, osfile_dep],
  ),
  suite: 'platform',
)

# tests/platform/: stopping the network thread with thousands of art
# downloads waiting (code-review ticket 04): the real network thread, alone
# and under the real Artwork Pipeline, with downloads held open by a local
# socket (the CLI harness's) that never answers.
test('test_net_shutdown',
  executable('test_net_shutdown', files('platform/test_net_shutdown.c') + osfile_test_os,
    include_directories: src_inc,
    dependencies: [artwork_dep, osfile_dep, http_curl_dep],
    link_with: test_support_cli,
  ),
  suite: 'platform',
  timeout: 60,
)

# tests/platform/: the network thread's per-host FIFO (code-review ticket
# 17, PL-5), pure.
test('test_net_queue',
  executable('test_net_queue', files('platform/test_net_queue.c'),
    include_directories: src_inc,
    dependencies: net_queue_dep,
  ),
  suite: 'platform',
)

# tests/platform/: the network thread against a slow local source (the CLI
# harness's fake source, one connection at a time): a timeout runs from
# when the request is sent, and stopping ends every waiting request once
# (code-review ticket 17).
test('test_net_curl',
  executable('test_net_curl', files('platform/test_net_curl.c'),
    include_directories: src_inc,
    dependencies: [http_curl_dep],
    link_with: test_support_cli,
  ),
  suite: 'platform',
  timeout: 60,
)

# tests/platform/: the art store (ticket 37b): keys, the files backend, the
# SQLite backend's dual writes, imports, concurrency and corruption.
test('test_art_store',
  executable('test_art_store', files('platform/test_art_store.c') + osfile_test_os,
    include_directories: src_inc,
    dependencies: [artwork_dep, osfile_dep, sqlite_dep, jpeg_dep, png_dep],
  ),
  suite: 'platform',
  timeout: 120,
)

# tests/platform/: the Win32 Display backend's pure rules (exact rates, the
# mode list, mirror and virtual devices, naming) and the one mode pick both
# backends use, on every OS.
test('test_display_mode_rules',
  executable('test_display_mode_rules', files('platform/test_display_mode_rules.c'),
    include_directories: src_inc,
    dependencies: display_shared_dep,
  ),
  suite: 'platform',
)

# tests/platform/: the Displays gone and back by name (presence.c, ticket
# 18), as the Win32 backend diffs them on SDL's display events; on every OS.
test('test_display_presence',
  executable('test_display_presence', files('platform/test_display_presence.c'),
    include_directories: src_inc,
    dependencies: display_shared_dep,
  ),
  suite: 'platform',
)

# tests/ui/: the renderer's pure layout and tween math, where the window
# counts as hidden (the Display lost, minimised, the display off), fullscreen or a window (ticket 34), the
# Windows pacer's vblank arithmetic, the art prefetch window, what Home does with a row below the screen, the title's fixed sizes and the font face table, the mpv cache options, the HDMI ELD's log line, the HDMI audio line (ticket 261), the mpv log's repeat counter, the loop's draw, prewarm, pump or sleep (loop_rules.c), which loop section held the loop (loop_slow.c), the end-file's detail (mpv_last_error.c), a fresh mpv's [mpv] names, log level and hwdec interop (mpv_setup.c), when the loop updates the pads (pad_poll_rules.c), when a stopped mpv counts as stuck (mpv_stop.c), what is kept awake (playback, the bench), which saved GL programs to delete, the dev aids' parsing, the accent colour's shades, the rail's bar and focus ring, the vector icons' snapping and coverage, and the bench's
# idle wakeup rules, whether the session's end waits for a call into the core to return (no SDL, GL or display), on every OS. The drawing itself is checked by screenshot
# (BIGSCREEN_SCREENSHOT), not here.
ui_tests = [
  'test_accent',
  'test_art_boxes',
  'test_atlas_alloc',
  'test_bench_rules',
  'test_cold_start',
  'test_core_calls',
  'test_dev_aids',
  'test_face_table',
  'test_display_follow',
  'test_hdmi_audio',
  'test_hdmi_eld',
  'test_hdr_rules',
  'test_home_rows',
  'test_icon_shape',
  'test_keep_awake',
  'test_list_scroll',
  'test_log_repeat',
  'test_loop_rules',
  'test_loop_slow',
  'test_mpv_cache',
  'test_mpv_files',
  'test_mpv_last_error',
  'test_mpv_setup',
  'test_mpv_stop',
  'test_page_layout',
  'test_pace_rules',
  'test_pad_poll_rules',
  'test_prefetch_rules',
  'test_program_cache_rules',
  'test_rail_layout',
  'test_text_wrap',
  'test_texture_rules',
  'test_texture_sched',
  'test_title_fit',
  'test_ui_math',
  'test_visibility',
  'test_window_mode',
]

foreach name : ui_tests
  exe = executable(name, files('ui/' + name + '.c'),
    include_directories: src_inc,
    dependencies: ui_math_dep,
  )
  test(name, exe, suite: 'ui')
endforeach

# tests/platform/: the shared Display restore policy (ADR 0011): the
# marker rules, Settle, the answer queue and the next-start backstop, over
# a fake Display backend in place of Wayland's or Win32's, on every OS (Windows reads the Display
# live, so a wrong restore there undoes a switch).
test('test_display_adapter',
  executable('test_display_adapter', files('platform/test_display_adapter.c') + osfile_test_os,
    include_directories: src_inc,
    link_with: bigscreen_display_port,
    dependencies: [core_dep, display_shared_dep, threads_dep, m_dep],
  ),
  suite: 'platform',
)

if host_system == 'windows'
  # tests/platform/: the Win32 Display backend's gone/back reading against
  # the real Displays (Wine's fake monitor, or the PC's).
  test('test_display_os_win32',
    executable('test_display_os_win32', files('platform/test_display_os_win32.c'),
      include_directories: src_inc,
      dependencies: display_dep,
    ),
    suite: 'platform',
  )

  # tests/platform/: the Win32 mode set and restore, the backend's
  # synchronous answers, the backstop over it and the revert at a clean
  # exit, under Wine's null display driver only (it skips itself anywhere
  # else: a real Display is switched by the hardware checklist). The mode
  # is one per wineserver and the tests above read it, so it runs alone.
  test('test_display_switch_win32',
    executable('test_display_switch_win32', files('platform/test_display_switch_win32.c') + osfile_test_os,
      include_directories: src_inc,
      dependencies: display_port_dep,
    ),
    is_parallel: false,
    suite: 'platform',
  )

  # test_display covers the Wayland library and stays Linux-only.
  subdir_done()
endif

# tests/ui/: the Wayland pacer's waits (pacer_linux.c, finding UL-2) on a
# real libwayland-client connection over a socketpair, with a fake
# compositor on a thread: answered, timed out, a signal, the compositor
# gone. Linux only; no display needed.
test('test_pacer_wayland',
  executable('test_pacer_wayland', files('ui/test_pacer_wayland.c'),
    include_directories: src_inc,
    dependencies: [ui_dep, threads_dep],
  ),
  suite: 'ui',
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

# tests/platform/: the display library (display.c) against the fake
# compositor: outputs and modes listed, an apply answered step by step,
# outputs and modes going away, the connection lost, wlr and no output
# management. Skips (77) without wayland-server.
if fake_compositor_found
  test('test_display_wayland',
    executable('test_display_wayland', files('platform/test_display_wayland.c'),
      include_directories: src_inc,
      dependencies: [display_dep, fake_compositor_dep],
    ),
    suite: 'platform',
  )
else
  test('test_display_wayland',
    executable('test_display_wayland', files('platform/skip_no_fake_compositor.c')),
    suite: 'platform',
  )
endif

# tests/platform/: the Linux Display backend (display_os_linux.c: the pump
# and the watcher thread) and the shared next-start backstop over it, with
# the real library, against the fake compositor. Skips (77) without
# wayland-server.
if fake_compositor_found
  test('test_display_os_linux',
    executable('test_display_os_linux', files('platform/test_display_os_linux.c'),
      include_directories: src_inc,
      dependencies: [display_dep, fake_compositor_dep],
    ),
    suite: 'platform',
  )
else
  test('test_display_os_linux',
    executable('test_display_os_linux', files('platform/skip_no_fake_compositor.c')),
    suite: 'platform',
  )
endif

# tests/platform/: the Display adapter over the real Linux backend and
# library, against the fake compositor: a lost connection survived by
# connecting again, once (DC-6). Skips (77) without wayland-server.
if fake_compositor_found
  test('test_display_adapter_wayland',
    executable('test_display_adapter_wayland', files('platform/test_display_adapter_wayland.c'),
      include_directories: src_inc,
      dependencies: [display_port_dep, fake_compositor_dep],
    ),
    suite: 'platform',
  )
else
  test('test_display_adapter_wayland',
    executable('test_display_adapter_wayland', files('platform/skip_no_fake_compositor.c')),
    suite: 'platform',
  )
endif

# tests/ui/: the rendering files with a real GL context (UR-7): gfx.c,
# text.c and textures.c on an offscreen EGL pbuffer (Mesa's surfaceless
# platform or an EGL device: no window, nothing on the desktop session),
# with an in-memory art store (render_gl_support.c). Only where EGL is
# found, so never in the Windows cross build; each exits 77 (skipped) on a
# machine with no EGL device. test_render_gl's cases that fail today
# because a review finding is real print "KNOWN (UR-n)" and pass; see its
# header for how to clear a mark or add a case. test_render_gl_stress
# (the review's stress_t.c) is meant for the sanitizer builds and quick
# enough (about 4 s) to run in every suite. Both close the display
# (eglTerminate), and Mesa then leaves nothing for LeakSanitizer to report.
egl_dep = dependency('egl', required: false)
if egl_dep.found()
  render_gl_sources = files('ui/render_gl_support.c', '../src/ui/gfx.c', '../src/ui/gfx_prof.c', '../src/ui/program_cache.c', '../src/ui/program_file.c',
                            '../src/ui/icons.c', '../src/ui/text.c',
                            '../src/ui/textures.c', '../src/ui/textures_stats.c', '../src/ui/texture_pool.c', '../src/ui/upload_loop.c', '../src/ui/upload_thread.c',
                            '../src/platform/art_codec.c')
  render_gl_deps = [core_dep, ui_math_dep, platform_dep, osfile_dep, art_image_dep, art_io_dep, epoxy_dep, egl_dep,
                    harfbuzz_dep, freetype_dep, png_dep, jpeg_dep, webp_dep, threads_dep, m_dep,
                    sdl3_dep.partial_dependency(compile_args: true, includes: true)]
  render_gl_args = ['-DRGL_FONT_DIR="' + (meson.project_source_root() / 'assets' / 'fonts') + '"']
  test('test_render_gl',
    executable('test_render_gl', files('ui/test_render_gl.c') + render_gl_sources,
      include_directories: src_inc,
      c_args: render_gl_args,
      dependencies: render_gl_deps,
    ),
    suite: 'ui',
    timeout: 120,
  )
  test('test_render_gl_stress',
    executable('test_render_gl_stress', files('ui/test_render_gl_stress.c') + render_gl_sources,
      include_directories: src_inc,
      c_args: render_gl_args,
      dependencies: render_gl_deps,
    ),
    suite: 'ui',
    timeout: 300,
  )
endif

# tests/tools/bench_*.c: the D-stalls benchmarks over a synthetic catalog
# of the reviewers' sizes (gen.h). Not tests: run them from a release build
# with `meson test -C <builddir> --benchmark` and compare with the parent
# commit in the same session. POSIX only (thread CPU time).
if host_system != 'windows'
  benchmark('bench_unplayable',
    executable('bench_unplayable', files('tools/bench_unplayable.c'),
      include_directories: src_inc,
      dependencies: [core_dep, sqlite_dep],
      build_by_default: false,
    ),
    timeout: 300,
  )
endif

# tests/tools/: packaging/flatpak/serve.sh publishes only the build's
# allowlist (finding BT-2): refusals, sums, and curl on a loopback port.
# A dev-box script, so not in the Windows cross build; skips (77) without
# curl or python3.
#
# tests/e2e/ (BT-5): the headless end-to-end smoke run, the real binary in
# a headless nested KWin on its own D-Bus session, against the fixture
# Sonarr/Radarr, with the fake Player; one test per BIGSCREEN_ACTIONS
# script. Linux only, and in suite `e2e`, which the default setup leaves
# out, so a plain `meson test` starts no compositor. Run it with
#   meson test -C <builddir> --setup e2e --suite e2e
# It skips (77) when kwin_wayland or another program it needs is missing.
if host_system == 'linux'
  # tools/check-switches.sh: every BIGSCREEN_* variable read through the
  # one table in src/platform/switches.c, and docs/environment.md's table the same set
  # (XC-16).
  test('check_switches', find_program('bash'),
    args: [meson.project_source_root() / 'tools' / 'check-switches.sh', meson.project_source_root()],
    suite: 'tools',
    timeout: 30,
  )

  test('test_serve_sh', find_program('bash'),
    args: [files('tools/test_serve_sh.sh'), meson.project_source_root() / 'packaging' / 'flatpak' / 'serve.sh'],
    suite: 'tools',
    timeout: 60,
  )
  # The check-mpv scripts' verdicts on canned logs (Codex BX-1, BX-2) and
  # check-mpv-dr.sh's private runtime dir (BX-7): the scripts themselves
  # need a GPU, Wine and a nested KWin.
  test('test_mpv_check_verdict', find_program('bash'),
    args: [files('tools/test_mpv_check_verdict.sh'), meson.project_source_root() / 'tools' / 'mpv-check-common.sh'],
    suite: 'tools',
    timeout: 30,
  )
  # tests/fixtures/serve_sources.py serves a --copies Movie's art from
  # Radarr's folder, not Sonarr's (Codex BX-6). Only where python3 is.
  python3 = find_program('python3', required: false)
  if python3.found()
    test('test_serve_sources', python3,
      args: ['-B', files('tools/test_serve_sources.py'), files('fixtures/serve_sources.py')],
      suite: 'tools',
      timeout: 60,
    )
    # tests/e2e/soak_curves.py, the soak run's verdict (ticket 64), on
    # made-up samples: growth after the warm-up fails, swings don't.
    test('test_soak_curves', python3,
      args: ['-B', files('tools/test_soak_curves.py'), meson.project_source_root() / 'tests' / 'e2e' / 'soak_curves.py'],
      suite: 'tools',
      timeout: 30,
    )
  endif

  smoke_sh = find_program('e2e/smoke.sh')
  foreach scenario : ['browse', 'play-stop', 'pointer-window', 'idle-sync']
    test('e2e_' + scenario.underscorify(), smoke_sh,
      args: [bigscreen_exe, meson.project_source_root(), scenario],
      suite: 'e2e',
      is_parallel: false,
      timeout: 300,
    )
  endforeach
endif
add_test_setup('default', exclude_suites: ['e2e'], is_default: true)
add_test_setup('e2e')

# Design D-stalls' benchmarks (tests/tools/bench_*.c over gen.h, one
# program): `meson test --benchmark` in a release build dir, on the parent
# commit and on the step's, compared as a ratio (tests/tools/bench.h).
benchmark('bench_stalls',
  executable('bench_stalls', files('tools/bench_stalls.c', 'tools/bench_home.c'),
    include_directories: src_inc,
    link_with: test_support_core,
    dependencies: [test_support_core_dep, sqlite_dep],
  ),
  suite: 'bench',
  timeout: 900,
)
# Benchmarks (release build: `meson test --benchmark`). Each prints its
# numbers; compare ratios against another commit in the same session.
bench_scratch = meson.current_build_dir() / 'bench-scratch'
bench_si = executable('bench_si', files('tools/bench_si.c'),
  include_directories: [src_inc, include_directories('tools')],
  c_args: ['-DBENCH_SI_BUILDER'],
  link_with: test_support_core,
  dependencies: [test_support_core_dep, sqlite_dep],
)
benchmark('bench_si', bench_si, args: [bench_scratch], suite: 'bench')
bench_pm = executable('bench_pm', files('tools/bench_pm.c'),
  include_directories: [src_inc, include_directories('tools')],
  link_with: test_support_core,
  dependencies: [test_support_core_dep],
)
benchmark('bench_pm', bench_pm, suite: 'bench')
bench_artwork = executable('bench_artwork', files('tools/bench_artwork.c'),
  include_directories: [src_inc, include_directories('tools')],
  link_with: test_support_core,
  dependencies: [test_support_core_dep, sqlite_dep],
)
benchmark('bench_artwork', bench_artwork, args: [bench_scratch], suite: 'bench')
