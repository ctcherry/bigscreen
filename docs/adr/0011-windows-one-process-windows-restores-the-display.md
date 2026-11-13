# Windows: one process, and Windows restores the display

On Windows bigscreen runs as a single process with no supervisor. ADR 0006's forking supervisor exists to put the display mode back after any exit, crash included. On Windows the OS does that itself: a mode set with `ChangeDisplaySettingsExW(..., CDS_FULLSCREEN)` is reverted to the registry (desktop) mode when the last process that set it ends. Microsoft documents the mode only as "temporary", but Wine's user32 conformance tests, which pass on real Windows, show the revert, and MPC-HC and MPC-BE rely on it. Decided in the wayfinder ticket "Choose the Windows process model".

Restore-on-crash stays a guarantee. It rests on that revert, plus the same marker, next-start backstop and early restore at Settle that Linux has. That a crash and a `TerminateProcess` revert the mode is a must-pass check on the Windows test PC. If it fails, a watcher is added: the exe spawns itself with a hidden `--supervised` argument, inheriting only the single-instance mutex and a "closing" event; it restores from the marker when the app exits and never restarts it. Fork isn't an option on Windows, and fork-without-exec into AppKit is unsafe on macOS, so spawn-self is the non-Linux shape of a watcher.

Under Wine (11.21, the null display driver) a mode set with `CDS_FULLSCREEN` is reverted when the process ends normally, a few tens of milliseconds after its handle is signalled, and is not reverted after `TerminateProcess`. The suite tests the first (`test_display_switch_win32`, under Wine only); the must-pass check on the Windows test PC stays the only proof of the second.

We considered building that watcher from the start, for symmetry with Linux. We didn't, because its one job is probably done by Windows already, and it would be a second process to start, raise through and debug.

## Consequences

- **Single instance:** a named mutex `Local\bigscreen-<SID>`, judged by whether it exists, not who owns it. The window class is registered with `SDL_RegisterApp("bigscreen")`.
- **Raise:** a second launch finds the window with `FindWindowW`, grants foreground with `AllowSetForegroundWindow(pid)` (Windows' counterpart of the xdg-activation token), and sends a registered message with `SendMessageTimeoutW`. A subclass of SDL's HWND receives it. There is no pipe and no listener thread. If the mutex exists but nothing answers, the second launch waits for it as on Linux.
- **Closing** keeps its meaning from ADR 0006's ticket-28 amendment: once the Resume Point is saved and the display is back, the window subclass goes and the app closes its mutex handle, so a relaunch starts fresh while a slow exit finishes.
- **Logoff and shutdown:** SDL3 drops `WM_QUERYENDSESSION`/`WM_ENDSESSION`, so the subclass handles them: never block, and on `WM_ENDSESSION` save the Resume Point and restore the display before returning.
- **Crashes** end the process at once: `SEM_NOGPFAULTERRORBOX` and `WER_FAULT_REPORTING_NO_UI`, so no error dialog holds the process, and with it the mode, alive.
- **Two executables:** a GUI-subsystem `bigscreen.exe`, and a console `bigscreen.com` launcher (found first through `PATHEXT`) that passes output and exit code through and turns Ctrl+C into `WM_CLOSE`.
- **Layering:** the parts common to every platform are written once over small per-OS interfaces. Single instance is a shared `instance.c` over `instance_os.h` (`lock_try`, `lock_release`, `raise_send`, `raise_listen_start`/`stop`; an opaque activation token rides on the request), with posix and win32 implementations. Display restore is one shared adapter (marker rules, backstop, settle, the answer queue) over a backend with `current_mode`, `set_mode` and `restore_desktop`, with Wayland and Win32 implementations. The watcher is platform-private: Linux keeps fork, Windows has none, macOS decides later.
- On Windows the TV is named by its CCD friendly name, the string `SDL_GetDisplayName` returns, and resolved to a `\\.\DISPLAYn` device when used, since those numbers move across reboots and hotplug.

## Amendment: one instance per data folder

Decided in the wayfinder ticket "Test isolation on Windows" (2026-11-09). A fixed per-user mutex and window class made parallel `meson test` runs see each other as "already running" and raise the wrong window. On Windows, and on macOS later (neither has a per-session runtime dir), the rule is **one bigscreen per data folder**:

- The mutex is `Local\bigscreen-<SID>-<key>` and the window class is registered as `bigscreen-<key>`. `<key>` is 16 hex digits of a hash of the resolved `%LOCALAPPDATA%\bigscreen` path, the folder holding `state.db`, the log and the display marker. Before hashing, the path is case-folded, `/`-separated and has no trailing slash. The registered raise message keeps its fixed name.
- A real user has one data folder, so nothing changes for them. Tests get isolation from redirecting `LOCALAPPDATA` (ADR 0012's environment-first amendment), with no test-only knob.
- Two copies started on purpose with different data folders run side by side, each with its own Watch State, cache and marker. If both switch the display mode, that's the user's doing; it is neither guarded against nor supported.
- Linux keeps its lock in `$XDG_RUNTIME_DIR` unchanged. That's one per session, which for a real user is the same thing. The divergence: two copies with different `XDG_DATA_HOME` in one session still exclude each other on Linux. Nobody needs that changed.

We rejected a test-only variable (e.g. `BIGSCREEN_INSTANCE`): it exists only for tests and can disagree with the folders actually in use.

## Amendment: assertions, and a session end inside a mode switch

Decided in the code review (findings DC-3 and UL-15, 2026-11-13).

- **Crashes** include a failed assertion and `abort()`. In a GUI-subsystem exe the UCRT shows an "Assertion failed!" message box by default, and `libmpv-2.dll` shares the exe's UCRT; SDL's own assertion handler shows one too. Either would hold the process, and the switched mode, alive. So at start the exe sets the CRT's error mode to stderr (`_set_error_mode(_OUT_TO_STDERR)`), drops the abort message (`_set_abort_behavior(0, _WRITE_ABORT_MSG)`), and sets `SDL_HINT_ASSERT` to `abort`. That an assertion ends the process at once with no dialog is a must-pass check on the Windows test PC (W9a).
- **Logoff and shutdown:** `WM_ENDSESSION` can arrive while the loop thread is inside a call into the core: a mode switch (`ChangeDisplaySettingsExW`) takes sent messages while it waits. Closing the session there would re-enter the Playback Controller mid-switch. So the loop counts its calls into the core; inside one, `WM_ENDSESSION` puts the Display back before returning as before, but saving the Resume Point waits until the call returns. If Windows ends the process first, that Resume Point is lost; the Display is still back.
