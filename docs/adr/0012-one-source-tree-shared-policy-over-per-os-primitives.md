# One source tree: shared policy over per-OS primitives

bigscreen builds for Linux, Windows and later macOS from one tree. Behaviour is written once. Each OS-touching concern is split into a shared file that holds the policy, a small `*_os.h` naming the primitives it needs, and per-OS implementations suffixed `_posix`, `_linux`, `_win32` or `_macos`, chosen by `host_machine.system()` in Meson (e.g. `instance.c` over `instance_os_{posix,win32}.c`, `clock_{posix,win32}.c`, `fs_{posix,win32}.c`, `osfile_{posix,win32}.c`, `pad_watcher_linux.c`). Shared `.c` files carry no `#ifdef _WIN32`; the one allowed exception is `src/compat.h`, for spellings that are truly one line. Decided in the wayfinder ticket "Shape of the portability layer", extending the layering first used for the process model (ADR 0011).

## Rules that follow

- **Core stays OS-free by writing portable code, not shims.** Where the core used libc functions Windows lacks (`vasprintf`, `timegm`, `gmtime_r`, `strcasecmp`), it gets portable versions in `util.c` (two-pass `vsnprintf`, days-from-civil arithmetic, ASCII case-folding). They are tested on Linux and need nothing on macOS.
- **Threads are pthreads on every OS.** Windows uses winpthreads from llvm-mingw, linked statically. We didn't use C11 `threads.h` because macOS doesn't have it, and a home-made wrapper would duplicate winpthreads.
- **Paths in the core are UTF-8 with `/` separators on every OS.** The pure path functions take a path style (posix or windows) and are tested in both styles on Linux. The core passes the host's style. Under the windows style, `C:/…` and `//server/share/…` are absolute (so `path_map.to` and config paths accept drive letters and UNC). `~/` and `~\` expand to the home directory, and rootless `\foo` or drive-relative `C:foo` are rejected. Backslashes appear only where a person reads a path, through one display function. The Win32 adapters convert to UTF-16 and `\` at the edge.
- **The Windows exe's manifest sets `activeCodePage=UTF-8` and `longPathAware`.** Our own adapters call the `W` APIs regardless, but third-party `fopen`/`getenv` (FreeType, libjpeg, …) then handle non-ASCII user names and media paths too.
- **Per-OS directory rules live in the core** (`bs_paths_from_env` with a host flavour and an injected lookup), so they stay testable. On Windows the platform answers `APPDATA`, `LOCALAPPDATA` and `USERPROFILE` from `SHGetKnownFolderPath`.
- **Platform-side file I/O goes through `osfile.h`**: open for read, open for append, create new, and write-temp-then-atomically-replace. Every handle is non-inheritable. This is because UCRT rejects the `"e"` fopen flag and `rename` doesn't replace an existing file on Windows.

## Considered options

A thin compatibility shim, with POSIX names implemented for Windows and `#ifdef`s where it leaked, would have been less work up front. We chose layering instead because it keeps each OS's code readable on its own, makes the macOS port a matter of adding `_macos` files, and keeps the Linux code the reference rather than an emulation target.
