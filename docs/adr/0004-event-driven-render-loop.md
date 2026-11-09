# Event-driven render loop, with bigscreen waking itself for gamepads

bigscreen's main loop blocks in `SDL_WaitEvent` or `SDL_WaitEventTimeout` until an event arrives or one of its own deadlines is due. It draws one frame per vsync only while something animates or has changed, and never while the window is hidden or occluded. Background work wakes the loop by pushing SDL events. Gamepads are the surprising part. SDL's default joystick auto-update makes the event wait poll about every millisecond whenever a pad is open: we measured about 855 wakeups/s and 5% CPU while idle. So bigscreen sets `SDL_HINT_AUTO_UPDATE_JOYSTICKS=0` and runs a small watcher thread that polls the pads' evdev nodes and `/dev/input`, then wakes the loop to call `SDL_UpdateJoysticks()` itself. With that, idle is under one wakeup per second.

## Consequences

- Hot-plug, repeat and stick handling become bigscreen's job rather than SDL's: the watcher triggers hot-plug detection, and d-pad/stick repeat runs off loop deadlines.
- Pads that SDL drives through HIDAPI/hidraw stream reports constantly. While one is connected, bigscreen falls back to polling and accepts the extra wakeups.
- Every animation must be time-based and declare when it ends, so the loop knows when it can block again.
- Measured with the render-loop spike (Intel UHD 630, 4K at 60Hz): see the wayfinder ticket "Can an SDL3 + OpenGL render loop meet the speed and idle targets?".

## Amendment: on Wayland, bigscreen paces from its own frame callback

"Draw one frame per vsync" can't be left to `SDL_GL_SetSwapInterval(1)` on Wayland. On linuxbox, with the TV/AVR in standby and the session locked (the normal daily state), KWin answers no frame callbacks and SDL raises no OCCLUDED. Buffers are still released, so an animating loop runs at GPU speed to a dark screen (~107 fps, ~100% GPU). With the display live, SDL's own wait costs 20–55% of a core at 60 Hz there. So on Wayland bigscreen sets swap interval 0, requests `wl_surface.frame` on a private event queue before each swap, and doesn't start the next frame until it is answered. A callback not answered within 100 ms means the output isn't presenting: bigscreen stops drawing and checks every 250 ms until one arrives. On X11 and gamescope it keeps swap interval 1. Measured with the wayfinder ticket "Why doesn't KDE Wayland pace swaps on linuxbox, and how should bigscreen pace frames?": 60 Hz, 4–10% CPU while animating, and 1% CPU in standby.

- Animation clocks keep running through a stall, so the screen comes back at the end state.
- A fully covered window still gets callbacks on KWin and keeps drawing its (short) animations.
- If waiting for the callback costs missed vsyncs, allow one frame in flight rather than going back to SDL's wait.

## Amendment: one frame in flight was measured and rejected (ticket 24)

`bigscreen --bench` can run with `BIGSCREEN_FRAMES_IN_FLIGHT=2`, which lets the next frame start while one frame callback is still unanswered. On the dev box (KDE Wayland, UHD 630, 3840x2015 at 60 Hz) it removed most missed vsyncs (0.0 to 2.7% in the animating phases, against 2 to 11% with one callback), but the loop drew 98 to 116 frames a second: KWin answers the two outstanding callbacks together, so the display shows every second frame and the GPU does twice the work. That breaks the "never draw faster than the display" bar, so the rule stays one frame per answered callback. The misses that remain are frame cost (GPU time at 4K), to be fixed in the renderer, not in the pacing. The flag stays as a dev measurement.
