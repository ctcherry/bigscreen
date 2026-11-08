# Event-driven render loop, with bigscreen waking itself for gamepads

bigscreen's main loop blocks in `SDL_WaitEvent` or `SDL_WaitEventTimeout` until an event arrives or one of its own deadlines is due. It draws one frame per vsync only while something animates or has changed, and never while the window is hidden or occluded. Background work wakes the loop by pushing SDL events. Gamepads are the surprising part. SDL's default joystick auto-update makes the event wait poll about every millisecond whenever a pad is open: we measured about 855 wakeups/s and 5% CPU while idle. So bigscreen sets `SDL_HINT_AUTO_UPDATE_JOYSTICKS=0` and runs a small watcher thread that polls the pads' evdev nodes and `/dev/input`, then wakes the loop to call `SDL_UpdateJoysticks()` itself. With that, idle is under one wakeup per second.

## Consequences

- Hot-plug, repeat and stick handling become bigscreen's job rather than SDL's: the watcher triggers hot-plug detection, and d-pad/stick repeat runs off loop deadlines.
- Pads that SDL drives through HIDAPI/hidraw stream reports constantly. While one is connected, bigscreen falls back to polling and accepts the extra wakeups.
- Every animation must be time-based and declare when it ends, so the loop knows when it can block again.
- Measured with the render-loop spike (Intel UHD 630, 4K at 60Hz): see the wayfinder ticket "Can an SDL3 + OpenGL render loop meet the speed and idle targets?".
