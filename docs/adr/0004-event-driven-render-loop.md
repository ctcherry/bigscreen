# Event-driven render loop, with bigscreen waking itself for gamepads

bigscreen's main loop blocks in `SDL_WaitEvent` or `SDL_WaitEventTimeout` until an event arrives or one of its own deadlines is due. It draws one frame per vsync only while something animates or has changed, and never while the window is hidden or occluded. Background work wakes the loop by pushing SDL events. Gamepads are the surprising part. SDL's default joystick auto-update makes the event wait poll about every millisecond whenever a pad is open: we measured about 855 wakeups/s and 5% CPU while idle. So bigscreen sets `SDL_HINT_AUTO_UPDATE_JOYSTICKS=0` and runs a small watcher thread that polls the pads' evdev nodes and `/dev/input`, then wakes the loop to call `SDL_UpdateJoysticks()` itself. With that, idle is under one wakeup per second.

## Consequences

- Hot-plug, repeat and stick handling become bigscreen's job rather than SDL's: the watcher triggers hot-plug detection, and d-pad/stick repeat runs off loop deadlines.
- Pads that SDL drives through HIDAPI/hidraw stream reports constantly. While one is connected, bigscreen falls back to polling and accepts the extra wakeups.
- Every animation must be time-based and declare when it ends, so the loop knows when it can block again.
- Measured with the render-loop spike (Intel UHD 630, 4K at 60Hz): see the wayfinder ticket "Can an SDL3 + OpenGL render loop meet the speed and idle targets?".

## Amendment: on Wayland, bigscreen paces from its own frame callback

"Draw one frame per vsync" can't be left to `SDL_GL_SetSwapInterval(1)` on Wayland. On linuxbox, with the TV/AVR in standby and the session locked (the normal daily state), KWin answers no frame callbacks and SDL raises no OCCLUDED. Buffers are still released, so an animating loop runs at GPU speed to a dark screen (~107 fps, ~100% GPU). With the display live, SDL's own wait costs 20–55% of a core at 60 Hz there. So on Wayland bigscreen sets swap interval 0, requests `wl_surface.frame` on a private event queue before each swap, and doesn't start the next frame until it is answered. Input is read again after that wait, so a press during it is in the frame that follows (review UL-11, 2026-11-13). Only input: the core's due deadline (a held key's repeat, a timer) waits for the next pass, after the swap, because its model rebuild and new-card work there ate into the time before KWin's latch and made swaps miss it (linuxbox's home-scroll, ticket 168, 2026-11-14). Every due timer waits so, not only a repeat: it is delayed by at most one frame, as before UL-11, and nothing can see that, since the core's other timers (sync schedules, the overlay's hide, countdowns, toasts, the graces) run on a scale of seconds; the renderer's animations are not core timers. A callback not answered within 100 ms means the output isn't presenting: bigscreen stops drawing and checks every 250 ms until one arrives. On X11 and gamescope it keeps swap interval 1. Measured with the wayfinder ticket "Why doesn't KDE Wayland pace swaps on linuxbox, and how should bigscreen pace frames?": 60 Hz, 4–10% CPU while animating, and 1% CPU in standby.

- Animation clocks keep running through a stall, so the screen comes back at the end state.
- A fully covered window still gets callbacks on KWin and keeps drawing its (short) animations.
- If waiting for the callback costs missed vsyncs, allow one frame in flight rather than going back to SDL's wait.

## Amendment: one frame in flight was measured and rejected (ticket 24)

`bigscreen --bench` can run with `BIGSCREEN_FRAMES_IN_FLIGHT=2`, which lets the next frame start while one frame callback is still unanswered. On the dev box (KDE Wayland, UHD 630, 3840x2015 at 60 Hz) it removed most missed vsyncs (0.0 to 2.7% in the animating phases, against 2 to 11% with one callback), but the loop drew 98 to 116 frames a second: KWin answers the two outstanding callbacks together, so the display shows every second frame and the GPU does twice the work. That breaks the "never draw faster than the display" bar, so the rule stays one frame per answered callback. The misses that remain are frame cost (GPU time at 4K), to be fixed in the renderer, not in the pacing. The flag stays as a dev measurement.

## Amendment: on Windows, DwmFlush after each swap

On winbox (Windows 10, GTX 9xx, 1080p60, a windowed-fullscreen WGL window under DWM), swap interval 1 alone didn't hold the loop to the display. NVIDIA's driver queues `SwapBuffers` and returns at once, then blocks a later frame's GL calls when its queue is full: `--bench` saw about 16.6 ms of frame "CPU" (the wait, inside the next frame's draw) and 62 to 70 fps between back-to-back frames (the first frames of each burst queue faster than the display). So `pacer_win32.c` calls `DwmFlush` after each swap, as Firefox's Windows vsync source does: the next frame starts just after DWM's vblank with an empty queue. Swap interval 1 stays, so a window that bypasses composition doesn't tear. When `SwapBuffers` itself spans a vblank two swaps running (a driver that waits there), the `DwmFlush` is skipped, so the two waits never halve the rate; one quick swap that happens to straddle a vblank doesn't count. `BIGSCREEN_DWM_FLUSH=0` turns it off for comparison. Confirmed by W13 on winbox: see the next amendment.

## Amendment (2026-11-12): DwmFlush pacing confirmed on winbox

W13 (`.scratch/windows-port/hardware-checklist.md`, Result lines) confirms it on the GTX 9xx at 1080p60, release builds:

- `c3be489` (2026-11-10, ticket 24): 59.6–60.1 fps in every phase, and `DwmFlush` skipped after 0 of 1239 swaps. The same build with `BIGSCREEN_DWM_FLUSH=0` brings back the old failure: 61.5–69.5 fps, about 16.6 ms frame "CPU" and about 20 ms CPU+GPU p95.
- `79c63a1` (2026-11-10, ticket 27): 0.00% missed vsyncs in every judged phase, in all 3 runs, one of them after a 4-minute gap.

`BIGSCREEN_DWM_FLUSH` stays as a dev switch. Still unmeasured: the skip path (a driver that blocks in `SwapBuffers`, possibly AMD or Intel, or a window DWM presents by independent flip) is only unit-tested, and winbox can't show a 120 Hz or VRR display.

## Amendment (2026-11-13): finding new pads on every OS (review finding UL-1)

With `SDL_HINT_AUTO_UPDATE_JOYSTICKS=0` SDL finds a new pad only inside `SDL_UpdateJoysticks()`; the hint also turns off SDL's own 3 s enumeration poll while no joystick is open. The text above has a hot-plug source only on Linux (inotify on `/dev/input`), so on Windows a pad that connected while none was open (plugged in after launch, or a wireless pad waking after it slept during a film) was never found until bigscreen restarted. The rule for when the loop calls `SDL_UpdateJoysticks()` and when it wakes for the pads is now one pure file, `src/ui/pad_poll_rules.c`, tested in `tests/ui/test_pad_poll_rules.c`:

- Every frame while drawing with a pad open; every 16 ms while an open pad can't be watched (HIDAPI on Linux, every pad on Windows), as before.
- Hot-plug sources: Linux, inotify, then one recheck 500 ms later (udev's permissions), as before. Windows: the window's subclass takes `WM_DEVICECHANGE` for HID device interfaces arriving or going (amended for ticket 224, 2026-11-14: it was every device interface class plus the `DBT_DEVNODES_CHANGED` broadcast, and a TV and AVR cycling woke the loop for the pads 17 times with no pad connected; HID is all SDL itself re-enumerates for, and an XInput pad comes with a HID collection too; `bs_pad_device_change_is_pad`), wakes the loop, and the loop checks again 350 ms and 2.1 s later, because SDL's own thread raises its "devices changed" flag 300 ms and 2 s after the message. A later message replaces the pending rechecks. Idle with no pad open still costs no wakeups.
- A backstop: while pads are on, no hot-plug source works (Windows without the device notification, Linux when the watcher or its inotify couldn't start, or its thread stopped) and no 16 ms poll is running, the loop calls `SDL_UpdateJoysticks()` every 3 s, as SDL itself would. That is 0.33 wakeups a second, inside the idle bar.

## Amendment (2026-11-13): a wake says why, and never draws by itself (review XC-6, UR-8)

Each `bs_ui_wake` carries a mask of what arrived (`BS_WAKE_*` in `ui.h`); the loop runs only the drains named and draws only if the Screen Model's revision moved, an animation runs, video plays, or a drain reports art that the last frame asked for (drawn or prefetched). A pad's evdev traffic that maps to no Action, art nobody asked for in the last frame and an HTTP answer that changes nothing draw no frame. Whether a pass draws, prewarms, pumps uploads or sleeps, and until when, is one pure function (`src/ui/loop_rules.c`). The idle upload pump runs only while a pump can make progress: one that took nothing, finished nothing and has no upload fence out stops the 8 ms pumping until a frame or a loader's result (UL-9). Any section of a pass that holds the loop for 100 ms or more is logged by name (`src/ui/loop_slow.c`). The exit line `wakes: ...` counts the wakes by source and the art wakes that asked for a frame.

## Amendment (2026-11-13): not presenting reaches the core (review finding UL-3)

When the loop can show nothing (a stall, or a hidden or minimised window, or a display that is off) it tells the core, and tells it when that ends. The Playback Controller pauses a playing film after 5 s of it, never during a mode change or its Settle, and holds an auto-started Episode at its first frame; presenting again resumes nothing. What the loop can't learn (a TV asleep behind an AVR that keeps the link up) it can't act on. What the Display port can see is the mode: on Windows a TV powered off and on behind an AVR comes back with the output put back to 60 Hz, and the core switches again (ticket 241); since ticket 260 the film is paused before that switch is asked and stays paused after it until Play, so a film doesn't play on to a TV that may still be off.

The loop's rule is one pure function, `bs_loop_presenting` (`src/ui/loop_rules.c`): not stalled and not hidden. The window hidden by the core's own Display loss (`bs_display_follow_hidden`) is not reported, or the core would be told of its own decision. The core is told once per change, with a reason for the log ("no frame callback", or `bs_visibility_why`: the display off, then minimised, then hidden); a new core after Try again starts out presenting.
