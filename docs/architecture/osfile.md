# src/osfile/: platform file I/O

Every file written outside the core goes through it (marker, log, artwork, screenshots, `--bench` output); never `fopen` with `"e"` or a bare `rename`.
Plain libc, no core headers, so the display library and the supervisor link it.
`osfile_win32.h` is the Win32 edge the Win32 adapters share: UTF-8 `/` paths to UTF-16 `\` (with `\\?\` for long ones) and Win32 errors to errno values.
