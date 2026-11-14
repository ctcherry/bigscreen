# The `bigscreen` binary: cli.c (every command, the same on every OS) over a
# per-OS entry point (main_*.c) and a plain launch's surroundings
# (app_os_*.c, app_os.h), with the window opened and closed the same way on
# every OS (app_window.c) and `display-modes` printed once (display_modes.c)
# over each OS's list of Displays.
# Dev builds run from the build tree and find the font in the sources. A
# Windows build cross-compiled on Linux runs under Wine, which sees the
# Linux side through drive Z:.
source_assets = meson.project_source_root() / 'assets'
if host_system == 'windows' and build_machine.system() != 'windows'
  source_assets = 'Z:' + source_assets
endif
# The Meson build type (debug, debugoptimized, release, ...), which the
# first log line and --version name beside the commit, so a debug build on
# the PC can be told from an optimised one (BT-1). A hand-set optimisation
# level makes the build type "custom"; then the level is named too.
build_type = get_option('buildtype')
if build_type == 'custom'
  build_type = 'custom -O' + get_option('optimization')
endif
build_type_arg = '-DBS_BUILD_TYPE="' + build_type + '"'
cli_args = [
  '-DBS_VERSION="' + meson.project_version() + '"',
  '-DBS_SOURCE_ASSETS_DIR="' + source_assets + '"',
  build_type_arg,
]
# The commit and date this build is from, for the first log line and
# --version (ticket 58): the same commit BUILD.txt states, from the same
# script. Run on every build; the header changes only when they do.
build_info_h = custom_target('bs_build_info.h',
  output: 'bs_build_info.h',
  command: [files('../../meson/build-commit.sh'), meson.project_source_root(), '@OUTPUT@'],
  build_always_stale: true,
)

if host_system == 'windows'
  # No Supervisor (ADR 0011); single instance is the mutex and window
  # message (instance_dep). app_os_win32.c has the Display, libmpv and the
  # Displays `display-modes` lists; app_window.c opens the window (src/ui/,
  # ui_dep), --bench included. wmain takes UTF-16 arguments (-municode).
  version_parts = (meson.project_version() + '.0.0.0').split('.')
  version4 = '.'.join(version_parts[0], version_parts[1], version_parts[2], version_parts[3])
  version_conf = configuration_data({
    'VERSION4': version4,
    'BS_VERSION_COMMAS': ','.join(version_parts[0], version_parts[1], version_parts[2], version_parts[3]),
    'BS_VERSION_STRING': '"' + meson.project_version() + '"',
  })
  manifest = configure_file(input: 'bigscreen.manifest.in', output: 'bigscreen.manifest', configuration: version_conf)
  version_h = configure_file(output: 'bigscreen_version.h', configuration: version_conf)
  windows = import('windows')
  cli_resources = windows.compile_resources('bigscreen.rc',
    depend_files: [manifest, files('../../assets/icon.ico')],
    include_directories: include_directories('.', '../../assets'),
  )

  bigscreen_exe = executable('bigscreen',
    files('main_win32.c', 'cli.c', 'shares_check.c', 'display_modes.c', 'app_os_win32.c', 'app_window.c') + cli_resources + [build_info_h],
    include_directories: src_inc,
    dependencies: [instance_dep, platform_dep, http_curl_dep, artwork_dep, ui_dep, display_port_dep],
    c_args: cli_args,
    # The debug symbols as bigscreen.pdb beside the exe (kept on the dev box
    # per build; the zip's exe is stripped).
    link_args: ['-municode', '-Wl,--pdb='],
    # GUI subsystem: a shortcut or double-click opens no console, and the
    # logs go to the log file. Consoles run bigscreen.com instead.
    win_subsystem: 'windows',
    install: true,
  )
  # bigscreen.com, the console launcher (launcher_win32.c): beside the exe,
  # so `bigscreen` typed in a console finds it first (PATHEXT has .COM
  # before .EXE). Win32 only, no core.
  bigscreen_com = executable('bigscreen', files('launcher_win32.c'),
    name_suffix: 'com',
    link_args: ['-municode'],
    win_subsystem: 'console',
    install: true,
  )
  # Shipped data sits beside the exe (bs_data_root_next_to_binary).
  install_data(
    files('../../assets/fonts/Inter-Regular.ttf', '../../assets/fonts/Inter-Medium.ttf',
          '../../assets/fonts/Inter-SemiBold.ttf', '../../assets/fonts/OFL.txt'),
    install_dir: get_option('bindir') / 'fonts',
  )
  subdir_done()
endif

# The watcher (watcher.h) is platform-private. On Linux it is the
# Supervisor (watcher_linux.c): libc, the instance layer and the display
# library only, so a plain launch can fork before SDL, GL or libmpv are
# initialised. Its own library so tests/cli/ can run it around a fake app.
# Windows has no watcher (ADR 0011).
bigscreen_watcher = static_library('bigscreen_watcher',
  files('watcher_linux.c'),
  include_directories: src_inc,
  dependencies: [instance_dep, display_dep],
)

watcher_dep = declare_dependency(
  link_with: bigscreen_watcher,
  include_directories: src_inc,
  dependencies: [instance_dep, display_dep],
)

bigscreen_exe = executable('bigscreen',
  [files('main_linux.c', 'cli.c', 'shares_check.c', 'display_modes.c', 'app_os_linux.c', 'app_window.c'),
   build_info_h],
  include_directories: src_inc,
  dependencies: [watcher_dep, instance_dep, platform_dep, http_curl_dep, ui_dep, display_port_dep],
  c_args: cli_args,
  install: true,
)
